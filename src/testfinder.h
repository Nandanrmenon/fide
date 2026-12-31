#pragma once

#include "project.h"

#include <QJsonObject>
#include <QList>
#include <QString>

// A test in a file, or a group of them, that can be run by itself.
struct TestMark {
    int line = 0; // from 0
    QString name;
    QString id; // with the names of the groups it is in

    bool operator==(const TestMark &) const = default;
};

// Finds tests the way the plugins describe.
namespace TestFinder {

// The entry of a plugin for a file in a project, or an empty object.
QJsonObject entryFor(const QString &path, const QString &root);
QList<TestMark> find(const QJsonObject &entry, const QString &text);
// What the commands of the entry may contain.
Variables variables(const TestMark &test, const QString &path, const QString &root);

} // namespace TestFinder
