#pragma once

#include <QtPlugin>

class QWidget;

// The browser is a library of its own that is only loaded when it is used, because the
// engine is much larger than the rest of Fide. The widget it makes has these slots:
// load(QUrl), reload() and fileSaved().
class BrowserModule
{
public:
    virtual ~BrowserModule() = default;
    virtual QWidget *create(QWidget *parent) = 0;

    // Null if this copy of Fide has no browser.
    static BrowserModule *load();
};

Q_DECLARE_INTERFACE(BrowserModule, "io.github.nahnah.Fide.BrowserModule/1")
