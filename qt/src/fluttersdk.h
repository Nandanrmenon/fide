#pragma once

#include <QString>

namespace FlutterSdk {

// Full path of the flutter tool: the configured one, then PATH, then common install folders.
QString findFlutter();
// The Dart bundled with that Flutter, so the analyzer matches the project's toolchain.
QString findDart();

// The flutter tool inside an SDK folder, or an empty string if it is not an SDK.
QString flutterInSdk(const QString &sdk);
void saveConfigured(const QString &flutter);

} // namespace FlutterSdk
