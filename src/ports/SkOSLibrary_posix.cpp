/*
 * Copyright 2015 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */
#include "include/core/SkTypes.h"
#if !defined(SK_BUILD_FOR_WIN)

#include "src/ports/SkOSLibrary.h"

#if defined(__XSDK__)
// xsdk titles are linked whole: no dynamic libraries to load.
void* SkLoadDynamicLibrary(const char*) { return nullptr; }
void* SkGetProcedureAddress(void*, const char*) { return nullptr; }
bool SkFreeDynamicLibrary(void*) { return false; }
#else

#include <dlfcn.h>

void* SkLoadDynamicLibrary(const char* libraryName) {
    return dlopen(libraryName, RTLD_LAZY);
}

void* SkGetProcedureAddress(void* library, const char* functionName) {
    return dlsym(library, functionName);
}

bool SkFreeDynamicLibrary(void* library) {
    return dlclose(library) == 0;
}
#endif // __XSDK__

#endif//!defined(SK_BUILD_FOR_WIN)
