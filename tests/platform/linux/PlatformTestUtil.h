#pragma once
// The test helpers that need the platform's image codecs or its sandbox, Linux's side. There are none
// yet: on Windows they write and read pictures through WIC (tests/platform/win/PlatformTestUtil.h),
// and the Linux image pipeline (PR 2a of #96) brings its own. Only TestUtil.h includes this.
