import Adw from 'gi://Adw?version=1';
import Gio from 'gi://Gio';
import System from 'system';
import { IdeWindow } from './window.js';

const app = new Adw.Application({
    application_id: 'dev.example.FlutterIde',
    flags: Gio.ApplicationFlags.DEFAULT_FLAGS,
});

app.connect('activate', () => new IdeWindow(app).present());
app.run([System.programInvocationName, ...System.programArgs]);
