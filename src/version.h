#pragma once
// The one place the version lives. build.ps1 -Version overrides it (CI passes the release tag).
#ifndef TW_VERSION_MAJOR
#define TW_VERSION_MAJOR 1
#define TW_VERSION_MINOR 5
#define TW_VERSION_PATCH 1
#endif

#define TW_STR2(x) #x
#define TW_STR(x) TW_STR2(x)
#define TW_VERSION_STRING TW_STR(TW_VERSION_MAJOR) "." TW_STR(TW_VERSION_MINOR) "." TW_STR(TW_VERSION_PATCH)
