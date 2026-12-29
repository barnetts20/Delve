#pragma once

// The only place the core knows Unreal exists. Unreal sets DELVECORE_API to its own
// export macro, which CoreTypes.h defines. The command-line build needs no macro.
#if defined(__UNREAL__)
#include "CoreTypes.h"
#endif

#ifndef DELVECORE_API
#define DELVECORE_API
#endif
