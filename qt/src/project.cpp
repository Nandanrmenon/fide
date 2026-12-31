#include "project.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>

namespace {

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(1'000'000) : QByteArray();
}

class Detector
{
public:
    explicit Detector(const QString &root) : m_dir(root) { m_project.root = root; }

    Project run()
    {
        custom();
        pubspec();
        node();
        rust();
        go();
        python();
        dotnet();
        jvm();
        php();
        ruby();
        cmake();
        make();
        return m_project;
    }

private:
    bool has(const QString &name) const { return m_dir.exists(name); }

    void kind(const QString &name)
    {
        m_kind = name;
        m_project.kinds << name;
    }
    Command command(const QString &name, const QString &line) const
    {
        QStringList parts = QProcess::splitCommand(line);
        const QString program = parts.takeFirst();
        return {name, program, parts, m_project.root, m_kind};
    }
    void runs(const char *name, const QString &line) { m_project.runs << command(QString::fromLatin1(name), line); }
    void task(const char *name, const QString &line) { m_project.tasks << command(QString::fromLatin1(name), line); }

    void custom()
    {
        const QJsonObject file = QJsonDocument::fromJson(read(Project::commandsFile(m_project.root))).object();
        m_kind = QStringLiteral("Custom");
        const auto add = [&](const QJsonArray &items, QList<Command> &out) {
            for (const QJsonValue &item : items) {
                const QString line = item[u"command"].toString().trimmed();
                if (line.isEmpty())
                    continue;
                Command c = command(item[u"name"].toString(line), line);
                if (const QString folder = item[u"folder"].toString(); !folder.isEmpty())
                    c.folder = QDir::cleanPath(m_dir.filePath(folder));
                out << c;
            }
        };
        add(file[u"run"].toArray(), m_project.runs);
        add(file[u"tasks"].toArray(), m_project.tasks);
    }

    void pubspec()
    {
        if (!has(QStringLiteral("pubspec.yaml")))
            return;
        static const QRegularExpression usesFlutter(QStringLiteral(R"(^\s+sdk:\s*["']?flutter)"),
                                                    QRegularExpression::MultilineOption);
        if (usesFlutter.match(QString::fromUtf8(read(m_dir.filePath(QStringLiteral("pubspec.yaml"))))).hasMatch()) {
            kind(QStringLiteral("Flutter"));
            // A package is run through its example app.
            m_project.flutterRoot = has(QStringLiteral("example/pubspec.yaml"))
                ? m_dir.filePath(QStringLiteral("example")) : m_project.root;
            task("Pub Get", QStringLiteral("flutter pub get"));
            task("Pub Upgrade", QStringLiteral("flutter pub upgrade"));
            task("Pub Upgrade (Major Versions)", QStringLiteral("flutter pub upgrade --major-versions"));
            task("Pub Outdated", QStringLiteral("flutter pub outdated"));
            task("Analyze", QStringLiteral("flutter analyze"));
            task("Test", QStringLiteral("flutter test"));
            task("Clean", QStringLiteral("flutter clean"));
            task("Doctor", QStringLiteral("flutter doctor"));
        } else {
            kind(QStringLiteral("Dart"));
            if (!m_dir.entryList({QStringLiteral("bin/*.dart")}).isEmpty()
                || !QDir(m_dir.filePath(QStringLiteral("bin"))).entryList({QStringLiteral("*.dart")}).isEmpty())
                runs("dart run", QStringLiteral("dart run"));
            task("Pub Get", QStringLiteral("dart pub get"));
            task("Pub Upgrade", QStringLiteral("dart pub upgrade"));
            task("Analyze", QStringLiteral("dart analyze"));
            task("Test", QStringLiteral("dart test"));
        }
    }

    void node()
    {
        if (!has(QStringLiteral("package.json")))
            return;
        const QJsonObject package =
            QJsonDocument::fromJson(read(m_dir.filePath(QStringLiteral("package.json")))).object();
        QJsonObject dependencies = package[u"dependencies"].toObject();
        const QJsonObject dev = package[u"devDependencies"].toObject();
        for (auto it = dev.begin(); it != dev.end(); ++it)
            dependencies[it.key()] = it.value();
        // The more specific framework comes first: a Next.js project also uses React.
        static const QList<QPair<QString, QString>> frameworks = {
            {QStringLiteral("next"), QStringLiteral("Next.js")}, {QStringLiteral("nuxt"), QStringLiteral("Nuxt")},
            {QStringLiteral("@sveltejs/kit"), QStringLiteral("SvelteKit")},
            {QStringLiteral("@angular/core"), QStringLiteral("Angular")},
            {QStringLiteral("astro"), QStringLiteral("Astro")}, {QStringLiteral("expo"), QStringLiteral("Expo")},
            {QStringLiteral("react-native"), QStringLiteral("React Native")},
            {QStringLiteral("electron"), QStringLiteral("Electron")},
            {QStringLiteral("@nestjs/core"), QStringLiteral("NestJS")},
            {QStringLiteral("svelte"), QStringLiteral("Svelte")}, {QStringLiteral("vue"), QStringLiteral("Vue")},
            {QStringLiteral("react"), QStringLiteral("React")}, {QStringLiteral("express"), QStringLiteral("Express")}};
        QString name = QStringLiteral("Node.js");
        for (const auto &[dependency, label] : frameworks) {
            if (dependencies.contains(dependency)) {
                name = label;
                break;
            }
        }
        kind(name);

        const QString manager = has(QStringLiteral("pnpm-lock.yaml")) ? QStringLiteral("pnpm")
            : has(QStringLiteral("yarn.lock"))                        ? QStringLiteral("yarn")
            : has(QStringLiteral("bun.lock")) || has(QStringLiteral("bun.lockb")) ? QStringLiteral("bun")
                                                                                  : QStringLiteral("npm");
        QStringList scripts = package[u"scripts"].toObject().keys();
        static const QStringList usual = {QStringLiteral("dev"), QStringLiteral("start"), QStringLiteral("serve"),
                                          QStringLiteral("preview")};
        for (const QString &script : usual)
            if (scripts.removeOne(script))
                m_project.runs << Command{script, manager, {QStringLiteral("run"), script}, m_project.root, m_kind};
        task("Install Dependencies", manager + QStringLiteral(" install"));
        for (const QString &script : std::as_const(scripts))
            m_project.tasks << Command{script, manager, {QStringLiteral("run"), script}, m_project.root, m_kind};
    }

    void rust()
    {
        if (!has(QStringLiteral("Cargo.toml")))
            return;
        kind(read(m_dir.filePath(QStringLiteral("Cargo.toml"))).contains("tauri") ? QStringLiteral("Tauri")
                                                                                 : QStringLiteral("Rust"));
        runs("cargo run", QStringLiteral("cargo run"));
        runs("cargo run (release)", QStringLiteral("cargo run --release"));
        task("Build", QStringLiteral("cargo build"));
        task("Build (Release)", QStringLiteral("cargo build --release"));
        task("Test", QStringLiteral("cargo test"));
        task("Clippy", QStringLiteral("cargo clippy"));
        task("Format", QStringLiteral("cargo fmt"));
        task("Clean", QStringLiteral("cargo clean"));
    }

    void go()
    {
        if (!has(QStringLiteral("go.mod")))
            return;
        kind(QStringLiteral("Go"));
        if (has(QStringLiteral("main.go")))
            runs("go run", QStringLiteral("go run ."));
        const QStringList commands = QDir(m_dir.filePath(QStringLiteral("cmd"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &name : commands)
            m_project.runs << Command{QStringLiteral("cmd/") + name, QStringLiteral("go"),
                                      {QStringLiteral("run"), QStringLiteral("./cmd/") + name}, m_project.root, m_kind};
        task("Build", QStringLiteral("go build ./..."));
        task("Test", QStringLiteral("go test ./..."));
        task("Vet", QStringLiteral("go vet ./..."));
        task("Tidy Modules", QStringLiteral("go mod tidy"));
    }

    void python()
    {
        const bool django = has(QStringLiteral("manage.py"));
        const bool requirements = has(QStringLiteral("requirements.txt"));
        const bool pyproject = has(QStringLiteral("pyproject.toml"));
        if (!django && !requirements && !pyproject && !has(QStringLiteral("setup.py")))
            return;
        const QByteArray manifest = (read(m_dir.filePath(QStringLiteral("requirements.txt")))
                                     + read(m_dir.filePath(QStringLiteral("pyproject.toml")))).toLower();
        const bool fastapi = manifest.contains("fastapi");
        const bool flask = manifest.contains("flask");
        kind(django ? QStringLiteral("Django") : fastapi ? QStringLiteral("FastAPI")
             : flask ? QStringLiteral("Flask") : QStringLiteral("Python"));
        if (django)
            runs("runserver", QStringLiteral("python manage.py runserver"));
        if (fastapi)
            for (const QString &module : {QStringLiteral("main"), QStringLiteral("app/main")})
                if (has(module + QStringLiteral(".py")))
                    runs("uvicorn", QStringLiteral("python -m uvicorn %1:app --reload")
                                        .arg(QString(module).replace(u'/', u'.')));
        if (flask && !fastapi)
            runs("flask run", QStringLiteral("python -m flask run --debug"));
        for (const QString &file : {QStringLiteral("main.py"), QStringLiteral("app.py")})
            if (has(file))
                m_project.runs << Command{file, QStringLiteral("python"), {file}, m_project.root, m_kind};
        task("Create Virtual Environment", QStringLiteral("python -m venv .venv"));
        if (requirements)
            task("Install Requirements", QStringLiteral("python -m pip install -r requirements.txt"));
        else if (pyproject)
            task("Install Project", QStringLiteral("python -m pip install -e ."));
        if (django) {
            task("Make Migrations", QStringLiteral("python manage.py makemigrations"));
            task("Migrate", QStringLiteral("python manage.py migrate"));
            task("Test", QStringLiteral("python manage.py test"));
        } else {
            task("Test (pytest)", QStringLiteral("python -m pytest"));
        }
    }

    void dotnet()
    {
        if (m_dir.entryList({QStringLiteral("*.csproj"), QStringLiteral("*.fsproj"), QStringLiteral("*.sln"),
                             QStringLiteral("*.slnx")}, QDir::Files).isEmpty())
            return;
        kind(QStringLiteral(".NET"));
        runs("dotnet run", QStringLiteral("dotnet run"));
        runs("dotnet watch", QStringLiteral("dotnet watch"));
        task("Restore", QStringLiteral("dotnet restore"));
        task("Build", QStringLiteral("dotnet build"));
        task("Test", QStringLiteral("dotnet test"));
        task("Clean", QStringLiteral("dotnet clean"));
    }

    void jvm()
    {
#ifdef Q_OS_WIN
        const QString wrapper = QStringLiteral("gradlew.bat"), maven = QStringLiteral("mvnw.cmd");
#else
        const QString wrapper = QStringLiteral("gradlew"), maven = QStringLiteral("mvnw");
#endif
        const bool kts = has(QStringLiteral("build.gradle.kts"));
        if (kts || has(QStringLiteral("build.gradle"))) {
            const QByteArray build = read(m_dir.filePath(kts ? QStringLiteral("build.gradle.kts") : QStringLiteral("build.gradle")));
            const bool spring = build.contains("org.springframework.boot");
            const bool android = build.contains("com.android.") || has(QStringLiteral("app/src/main/AndroidManifest.xml"));
            const QString gradle = has(wrapper) ? QStringLiteral("./") + wrapper : QStringLiteral("gradle");
            kind(android ? QStringLiteral("Android") : spring ? QStringLiteral("Spring Boot") : QStringLiteral("Gradle"));
            if (spring)
                runs("bootRun", gradle + QStringLiteral(" bootRun"));
            else if (!android)
                runs("gradle run", gradle + QStringLiteral(" run"));
            else
                task("Install Debug on Device", gradle + QStringLiteral(" installDebug"));
            task("Build", gradle + QStringLiteral(" build"));
            task("Test", gradle + QStringLiteral(" test"));
            task("Clean", gradle + QStringLiteral(" clean"));
        }
        if (has(QStringLiteral("pom.xml"))) {
            const bool spring = read(m_dir.filePath(QStringLiteral("pom.xml"))).contains("spring-boot");
            const QString mvn = has(maven) ? QStringLiteral("./") + maven : QStringLiteral("mvn");
            kind(spring ? QStringLiteral("Spring Boot") : QStringLiteral("Maven"));
            if (spring)
                runs("spring-boot:run", mvn + QStringLiteral(" spring-boot:run"));
            task("Package", mvn + QStringLiteral(" package"));
            task("Test", mvn + QStringLiteral(" test"));
            task("Clean", mvn + QStringLiteral(" clean"));
        }
    }

    void php()
    {
        const bool laravel = has(QStringLiteral("artisan"));
        if (!laravel && !has(QStringLiteral("composer.json")))
            return;
        kind(laravel ? QStringLiteral("Laravel") : QStringLiteral("PHP"));
        if (laravel)
            runs("artisan serve", QStringLiteral("php artisan serve"));
        task("Composer Install", QStringLiteral("composer install"));
        if (laravel) {
            task("Migrate", QStringLiteral("php artisan migrate"));
            task("Test", QStringLiteral("php artisan test"));
        }
    }

    void ruby()
    {
        if (!has(QStringLiteral("Gemfile")))
            return;
        const bool rails = has(QStringLiteral("bin/rails"));
        kind(rails ? QStringLiteral("Rails") : QStringLiteral("Ruby"));
        if (rails)
            runs("rails server", QStringLiteral("ruby bin/rails server"));
        task("Bundle Install", QStringLiteral("bundle install"));
        if (rails) {
            task("Migrate", QStringLiteral("ruby bin/rails db:migrate"));
            task("Test", QStringLiteral("ruby bin/rails test"));
        }
    }

    void cmake()
    {
        if (!has(QStringLiteral("CMakeLists.txt")))
            return;
        kind(QStringLiteral("CMake"));
        task("Configure", QStringLiteral("cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON"));
        task("Build", QStringLiteral("cmake --build build --parallel"));
        task("Test", QStringLiteral("ctest --test-dir build --output-on-failure"));
    }

    void make()
    {
        if (!has(QStringLiteral("Makefile")) && !has(QStringLiteral("makefile")))
            return;
        kind(QStringLiteral("Make"));
        const QString file = has(QStringLiteral("Makefile")) ? QStringLiteral("Makefile") : QStringLiteral("makefile");
        const QString text = QString::fromUtf8(read(m_dir.filePath(file)));
        static const QRegularExpression target(QStringLiteral(R"(^([A-Za-z0-9][\w.\-]*)\s*:(?!=))"),
                                               QRegularExpression::MultilineOption);
        QStringList names;
        for (auto it = target.globalMatch(text); it.hasNext() && names.size() < 30;)
            if (const QString name = it.next().captured(1); !names.contains(name))
                names << name;
        for (const QString &name : std::as_const(names))
            (name == u"run" ? m_project.runs : m_project.tasks)
                << Command{QStringLiteral("make ") + name, QStringLiteral("make"), {name}, m_project.root, m_kind};
    }

    QDir m_dir;
    QString m_kind;
    Project m_project;
};

} // namespace

QString Command::text() const
{
    QStringList parts = {program};
    for (const QString &argument : arguments)
        parts << (argument.contains(u' ') || argument.isEmpty() ? u'"' + argument + u'"' : argument);
    return parts.join(u' ');
}

Project Project::detect(const QString &root)
{
    return Detector(root).run();
}

QString Project::commandsFile(const QString &root)
{
    return QDir(root).filePath(QStringLiteral(".fide.json"));
}

QByteArray Project::commandsTemplate()
{
    return R"({
  "run": [
    { "name": "Example", "command": "echo Hello from Fide", "folder": "." }
  ],
  "tasks": [
    { "name": "Example Task", "command": "echo Done" }
  ]
}
)";
}
