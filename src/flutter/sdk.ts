import GLib from 'gi://GLib';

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
