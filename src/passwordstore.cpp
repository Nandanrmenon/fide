#include "passwordstore.h"

#include <QHash>
#include <QTimer>

#include <optional>

#if defined(Q_OS_WIN)
#define NOMINMAX
#include <windows.h>
#include <wincred.h>
#elif defined(Q_OS_MACOS)
#include <Security/Security.h>
#else
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QMap>
#endif

namespace {

std::optional<QHash<QString, QString>> memory;

// Answers never come before the call returns.
void later(std::function<void()> call)
{
    QTimer::singleShot(0, std::move(call));
}

} // namespace

#if defined(Q_OS_WIN)

namespace {

std::wstring target(const QString &key)
{
    return (QStringLiteral("Fide/") + key).toStdWString();
}

QString readNow(const QString &key)
{
    PCREDENTIALW found = nullptr;
    if (!CredReadW(target(key).c_str(), CRED_TYPE_GENERIC, 0, &found))
        return {};
    const QString out = QString::fromUtf8(reinterpret_cast<const char *>(found->CredentialBlob), qsizetype(found->CredentialBlobSize));
    CredFree(found);
    return out;
}

bool writeNow(const QString &key, const QString &secret)
{
    std::wstring name = target(key), user = L"Fide";
    QByteArray bytes = secret.toUtf8();
    CREDENTIALW entry = {};
    entry.Type = CRED_TYPE_GENERIC;
    entry.TargetName = name.data();
    entry.UserName = user.data();
    entry.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    entry.CredentialBlobSize = DWORD(bytes.size());
    entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&entry, 0);
}

void removeNow(const QString &key)
{
    CredDeleteW(target(key).c_str(), CRED_TYPE_GENERIC, 0);
}

} // namespace

#elif defined(Q_OS_MACOS)

namespace {

// Which entry is meant. The caller releases it.
CFMutableDictionaryRef query(const QString &key)
{
    CFMutableDictionaryRef out = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef account = key.toCFString();
    CFDictionarySetValue(out, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(out, kSecAttrService, CFSTR("Fide"));
    CFDictionarySetValue(out, kSecAttrAccount, account);
    CFRelease(account);
    return out;
}

QString readNow(const QString &key)
{
    CFMutableDictionaryRef wanted = query(key);
    CFDictionarySetValue(wanted, kSecReturnData, kCFBooleanTrue);
    CFTypeRef found = nullptr;
    const OSStatus status = SecItemCopyMatching(wanted, &found);
    CFRelease(wanted);
    if (status != errSecSuccess || !found)
        return {};
    const QString out = QString::fromUtf8(QByteArray::fromCFData(static_cast<CFDataRef>(found)));
    CFRelease(found);
    return out;
}

void removeNow(const QString &key)
{
    CFMutableDictionaryRef wanted = query(key);
    SecItemDelete(wanted);
    CFRelease(wanted);
}

bool writeNow(const QString &key, const QString &secret)
{
    removeNow(key);
    CFMutableDictionaryRef entry = query(key);
    CFDataRef data = secret.toUtf8().toCFData();
    CFDictionarySetValue(entry, kSecValueData, data);
    const OSStatus status = SecItemAdd(entry, nullptr);
    CFRelease(data);
    CFRelease(entry);
    return status == errSecSuccess;
}

} // namespace

#else

// ---- The Secret Service, https://specifications.freedesktop.org/secret-service ----

using Attributes = QMap<QString, QString>;

struct Secret {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};
Q_DECLARE_METATYPE(Secret)

QDBusArgument &operator<<(QDBusArgument &out, const Secret &secret)
{
    out.beginStructure();
    out << secret.session << secret.parameters << secret.value << secret.contentType;
    out.endStructure();
    return out;
}

const QDBusArgument &operator>>(const QDBusArgument &in, Secret &secret)
{
    in.beginStructure();
    in >> secret.session >> secret.parameters >> secret.value >> secret.contentType;
    in.endStructure();
    return in;
}

namespace {

const QString kService = QStringLiteral("org.freedesktop.secrets"), kRoot = QStringLiteral("/org/freedesktop/secrets"),
              kInterface = QStringLiteral("org.freedesktop.Secret.");

using Paths = QList<QDBusObjectPath>;
using Answer = std::function<void(const QVariantList &results)>; // empty if it failed

void call(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments, Answer done)
{
    if (!QDBusConnection::sessionBus().isConnected()) // there would be no answer at all
        return later([done] { done({}); });
    QDBusMessage message = QDBusMessage::createMethodCall(kService, path, kInterface + interface, method);
    message.setArguments(arguments);
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message));
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [watcher, done] {
        watcher->deleteLater();
        const QDBusMessage reply = watcher->reply();
        done(reply.type() == QDBusMessage::ReplyMessage ? reply.arguments() : QVariantList());
    });
}

} // namespace

// Waits for an answer of the user.
class SecretPrompt : public QObject
{
    Q_OBJECT

public:
    static void show(const QDBusObjectPath &path, std::function<void(bool ok, const QVariant &result)> done)
    {
        if (path.path() == u"/" || path.path().isEmpty())
            return done(true, {});
        auto *prompt = new SecretPrompt;
        prompt->m_done = std::move(done);
        QDBusConnection::sessionBus().connect(kService, path.path(), kInterface + QStringLiteral("Prompt"), QStringLiteral("Completed"), prompt,
                                              SLOT(completed(bool, QDBusVariant)));
        call(path.path(), QStringLiteral("Prompt"), QStringLiteral("Prompt"), {QString()}, [](const QVariantList &) {});
    }

private slots:
    void completed(bool dismissed, const QDBusVariant &result)
    {
        deleteLater();
        if (m_done)
            std::exchange(m_done, {})(!dismissed, result.variant());
    }

private:
    std::function<void(bool, const QVariant &)> m_done;
};

namespace {

QDBusObjectPath pathIn(const QVariantList &results, int index)
{
    return qvariant_cast<QDBusObjectPath>(results.value(index));
}

Attributes attributes(const QString &key)
{
    return {{QStringLiteral("application"), QStringLiteral("fide")}, {QStringLiteral("account"), key}};
}

// The collection for passwords, unlocked, and a session. Both are empty if that fails.
void open(std::function<void(const QDBusObjectPath &collection, const QDBusObjectPath &session)> done)
{
    qDBusRegisterMetaType<Secret>();
    qDBusRegisterMetaType<Attributes>();
    const auto fail = [done] { done({}, {}); };
    const QString service = QStringLiteral("Service");
    // Not encrypted once more: the bus is only for this user.
    call(kRoot, service, QStringLiteral("OpenSession"), {QStringLiteral("plain"), QVariant::fromValue(QDBusVariant(QString()))}, [=](const QVariantList &opened) {
        const QDBusObjectPath session = pathIn(opened, 1);
        if (session.path().isEmpty())
            return fail();
        call(kRoot, service, QStringLiteral("ReadAlias"), {QStringLiteral("default")}, [=](const QVariantList &alias) {
            const QDBusObjectPath collection = pathIn(alias, 0);
            if (collection.path().isEmpty())
                return fail();
            if (collection.path() == u"/") { // the first password of this user
                const QVariantMap properties = {{kInterface + QStringLiteral("Collection.Label"), QStringLiteral("Default")}};
                return call(kRoot, service, QStringLiteral("CreateCollection"), {properties, QStringLiteral("default")}, [=](const QVariantList &created) {
                    if (created.size() < 2)
                        return fail();
                    SecretPrompt::show(pathIn(created, 1), [=](bool ok, const QVariant &result) {
                        const QDBusObjectPath now = pathIn(created, 0), asked = qvariant_cast<QDBusObjectPath>(result);
                        done(!ok ? QDBusObjectPath() : now.path() == u"/" ? asked : now, session);
                    });
                });
            }
            call(kRoot, service, QStringLiteral("Unlock"), {QVariant::fromValue(Paths{collection})}, [=](const QVariantList &unlocked) {
                if (unlocked.size() < 2)
                    return fail();
                SecretPrompt::show(pathIn(unlocked, 1), [=](bool ok, const QVariant &) { done(ok ? collection : QDBusObjectPath(), session); });
            });
        });
    });
}

void find(const QString &key, std::function<void(const Paths &items, const QDBusObjectPath &session)> done)
{
    open([=](const QDBusObjectPath &collection, const QDBusObjectPath &session) {
        if (collection.path().isEmpty())
            return done({}, session);
        call(collection.path(), QStringLiteral("Collection"), QStringLiteral("SearchItems"), {QVariant::fromValue(attributes(key))},
             [=](const QVariantList &found) { done(qdbus_cast<Paths>(found.value(0)), session); });
    });
}

} // namespace

#endif

void PasswordStore::useMemoryForTesting()
{
    memory.emplace();
}

void PasswordStore::read(const QString &key, std::function<void(const QString &)> done)
{
    if (memory)
        return later([=] { done(memory->value(key)); });
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    later([=] { done(readNow(key)); });
#else
    find(key, [=](const Paths &items, const QDBusObjectPath &session) {
        if (items.isEmpty())
            return done({});
        call(items.first().path(), QStringLiteral("Item"), QStringLiteral("GetSecret"), {QVariant::fromValue(session)},
             [=](const QVariantList &results) { done(results.isEmpty() ? QString() : QString::fromUtf8(qdbus_cast<Secret>(results.first()).value)); });
    });
#endif
}

void PasswordStore::write(const QString &key, const QString &secret, std::function<void(bool)> done)
{
    if (memory) {
        memory->insert(key, secret);
        return later([=] { done(true); });
    }
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    later([=] { done(writeNow(key, secret)); });
#else
    open([=](const QDBusObjectPath &collection, const QDBusObjectPath &session) {
        if (collection.path().isEmpty())
            return done(false);
        const QVariantMap properties = {{kInterface + QStringLiteral("Item.Label"), QStringLiteral("Fide: %1").arg(key)},
                                        {kInterface + QStringLiteral("Item.Attributes"), QVariant::fromValue(attributes(key))}};
        const Secret value{session, {}, secret.toUtf8(), QStringLiteral("text/plain")};
        call(collection.path(), QStringLiteral("Collection"), QStringLiteral("CreateItem"), {properties, QVariant::fromValue(value), true}, [=](const QVariantList &created) {
            if (created.size() < 2)
                return done(false);
            SecretPrompt::show(pathIn(created, 1), [=](bool ok, const QVariant &) { done(ok); });
        });
    });
#endif
}

void PasswordStore::remove(const QString &key)
{
    if (memory) {
        memory->remove(key);
        return;
    }
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    removeNow(key);
#else
    find(key, [](const Paths &items, const QDBusObjectPath &) {
        for (const QDBusObjectPath &item : items)
            call(item.path(), QStringLiteral("Item"), QStringLiteral("Delete"), {}, [](const QVariantList &deleted) {
                if (!deleted.isEmpty())
                    SecretPrompt::show(pathIn(deleted, 0), [](bool, const QVariant &) {});
            });
    });
#endif
}

#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
#include "passwordstore.moc"
#endif
