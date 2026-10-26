import Adw from 'gi://Adw?version=1';
import Gio from 'gi://Gio';
import System from 'system';
import { WelcomeWindow } from './window.js'; // <--- Import WelcomeWindow here

const app = new Adw.Application({
    application_id: 'io.github.nahnah.Fide',
    flags: Gio.ApplicationFlags.DEFAULT_FLAGS,
});

app.connect('activate', () => new WelcomeWindow(app).present());
app.run([System.programInvocationName, ...System.programArgs]);