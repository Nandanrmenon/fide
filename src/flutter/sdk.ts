import GLib from 'gi://GLib';

const SDK_FILE = GLib.build_filenamev([GLib.get_user_config_dir(), 'fide', 'flutter-sdk']);

export function loadConfiguredFlutter(): string | null {
    try {
        const [, bytes] = GLib.file_get_contents(SDK_FILE);
        const path = new TextDecoder().decode(bytes).trim();
        return path && GLib.file_test(path, GLib.FileTest.IS_EXECUTABLE) ? path : null;
    } catch {
        return null;
    }
}

export function saveConfiguredFlutter(path: string) {
    try {
        GLib.mkdir_with_parents(GLib.path_get_dirname(SDK_FILE), 0o755);
        GLib.file_set_contents(SDK_FILE, path);
    } catch (e) {
        console.error('Could not save Flutter SDK preference:', e);
    }
}

export function flutterFromSdk(sdk: string): string | null {
    const executable = GLib.build_filenamev([sdk, 'bin', 'flutter']);
    return GLib.file_test(executable, GLib.FileTest.IS_EXECUTABLE) ? executable : null;
}

// Prefer the Dart SDK bundled with Flutter so the analyzer matches the project's toolchain.
export function findDart(): string {
    const flutter = GLib.find_program_in_path('flutter');
    if (flutter) {
        let p = flutter;
        try {
            // Follow one level of symlink (e.g. /usr/bin/flutter -> /opt/flutter/bin/flutter).
            p = GLib.canonicalize_filename(GLib.file_read_link(p), GLib.path_get_dirname(p));
        } catch { /* not a symlink */ }

        const root = GLib.path_get_dirname(GLib.path_get_dirname(p));
        const dart = GLib.build_filenamev([root, 'bin', 'cache', 'dart-sdk', 'bin', 'dart']);
        if (GLib.file_test(dart, GLib.FileTest.IS_EXECUTABLE)) return dart;
    }
    return GLib.find_program_in_path('dart') ?? 'dart';
}

export function findFlutter(): string | null {
    return GLib.find_program_in_path('flutter');
}
