// Stand-in for common/System/Util.h, which assumes 32-bit pointers
#pragma once
#include <System/Types.h>
#ifndef ATTRIBUTE_ALIGN
#define ATTRIBUTE_ALIGN(v) __attribute__((aligned(v)))
#endif
