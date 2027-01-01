#pragma once

#include <QString>

#include <functional>

// Where the system keeps passwords: the Secret Service on Linux (KWallet, GNOME Keyring), the
// keychain on macOS and the credential manager on Windows. It may ask the user to unlock it.
namespace PasswordStore {

// Empty if there is none, or the user did not unlock it.
void read(const QString &key, std::function<void(const QString &secret)> done);
void write(const QString &key, const QString &secret, std::function<void(bool ok)> done);
void remove(const QString &key);
// Keeps them in memory from now on.
void useMemoryForTesting();

} // namespace PasswordStore
