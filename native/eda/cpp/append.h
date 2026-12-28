#pragma once

#include "types.h"

namespace EdaCpp {
// Discover named sets without following links or exposing individual members
// as independent choices. The caller supplies a native directory selection.
QJsonObject discoverAppendLibraries(const QString &directory);

// Only the named library is eligible. The caller owns the private staging
// directory and must wait for publication to finish before disposing of it.
QJsonObject appendLibrary(const Job &staged, const QString &format, const QString &targetDir,
                          const QJsonObject &expected = {});

namespace Append {
bool validLibrary(const QString &name);
bool embeddedModels(const QString &path);
// Build a new, verified copy without ever opening the original for writing.
// Return true if a replacement was produced. Validation errors throw QString.
bool symbols(const QString &existing, const QString &incoming, const QString &result);
bool altium(const QString &existing, const QString &incoming, const QString &result);
} // namespace Append
} // namespace EdaCpp
