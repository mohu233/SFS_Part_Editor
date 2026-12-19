#ifndef BLUEPRINTFILES_H
#define BLUEPRINTFILES_H

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace BlueprintFiles {

struct Input
{
    QByteArray blueprint;
    QString name;
    QString version;
};

QString defaultVersion();

bool selectPaths(const QStringList &files, QString *blueprintPath, QString *versionPath, QString *error = nullptr);

// An explicit version takes precedence over a sibling Version.txt.
bool read(const QString &blueprintPath, const QString &versionPath, Input *input, QString *error = nullptr);

bool validateExport(const QString &version, const QByteArray &blueprint, QString *error = nullptr);

bool write(const QString &parentFolder, const QString &name, const QString &version,
           const QByteArray &blueprint, QString *resultDir = nullptr, QString *error = nullptr);

}

#endif
