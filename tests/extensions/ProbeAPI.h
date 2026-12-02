#pragma once
#include "sage/scene/ComponentRegistry.h"

// Test-only C entry point, deliberately built with the same toolchain as host.
// It is not the editor plugin ABI and does not link another copy of the engine.
using ExtensionEvent = void (*)(const char*);
using DescribeExtension = void (*)(sage::scene::ComponentType*, ExtensionEvent);
