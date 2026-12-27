#pragma once

#include "updater/UpdaterTransaction.h"

#include <string>

namespace updater
{
// The signed release manifest names the oldest helper allowed to install it.
// Fails closed when the transaction carries no verified minimum.
bool helperMeetsSignedMinimum(const Transaction &transaction, std::string &errorOut);
bool extractAndValidatePackage(const Transaction &transaction, std::string &errorOut);
} // namespace updater
