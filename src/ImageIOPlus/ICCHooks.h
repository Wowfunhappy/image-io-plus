/* Hooks that keep untrusted ICC bytes out of ColorSync's parsers. */
#ifndef IIOPLUS_ICC_HOOKS_H
#define IIOPLUS_ICC_HOOKS_H

#include "Host.h"

bool IIOPlusInstallICCHooks(IIOPlusImageIO *imageio);

#endif
