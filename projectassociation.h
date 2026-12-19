#ifndef PROJECTASSOCIATION_H
#define PROJECTASSOCIATION_H

#include <QString>

namespace ProjectAssociation {

// Registers the application for the current user. An existing default is preserved.
bool registerCurrentUser(const QString &executable, QString *error = nullptr);

// Removes the association registered to this executable for the current user.
bool unregisterCurrentUser(const QString &executable, QString *error = nullptr);

}

#endif
