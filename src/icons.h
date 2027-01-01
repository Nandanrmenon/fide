#pragma once

#include <QIcon>

// Drawn here because the media icons of many styles are black, which can't be seen on a
// dark toolbar. These colors are readable on both light and dark ones.
namespace Icons {

enum Shape { Play, Stop, Bolt, Restart, Back, Forward, Home, Overview, Rotate, Power, Copy, Check, Bug, Pause, StepOver, StepInto, StepOut, LeftPanel, RightPanel,
             Files, Branch, Search, List, Globe, Phone, NewFolder, Plugins, Sliders,
             Pencil, Contrast, Keyboard, Braces, Code, Terminal, Layers, Wrench, Add,
             Up, Down, More, Commit, Request, DraftRequest, Issue, Cross, Undo, Chat, Info };

QIcon get(Shape shape);

} // namespace Icons
