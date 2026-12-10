#pragma once
#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver {};
} // namespace Core::Loader

#define LIB_FUNCTION(nid, lib, ver1, lib2, ver2, ver3, fn) ((void)(fn))
