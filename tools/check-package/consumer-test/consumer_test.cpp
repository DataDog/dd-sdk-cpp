// Unless explicitly stated otherwise all files in this repository are licensed under the
// Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <cstdio>

#include "datadog.h"

// Prints whether each crash handler is compiled into the SDK, e.g. 'inprocess=1
// crashpad=1', for tools/check-package/main.py to compare against the package's build
// configuration. Taking the address of dd_crash_reporting_init ensures that the
// executable links the code that initializes each handler, without running it. When the
// package doesn't include Crash Reporting (CONSUMER_TEST_CRASH_REPORTING is undefined),
// its API doesn't exist, so neither handler is available.
int main() {
  bool has_inprocess = false;
  bool has_crashpad = false;
#ifdef CONSUMER_TEST_CRASH_REPORTING
  void* volatile init = reinterpret_cast<void*>(&dd_crash_reporting_init);
  if (init == nullptr) {
    return 1;
  }

  dd_crash_reporting_config_t* config = dd_crash_reporting_config_create();
  has_inprocess =
      dd_crash_reporting_config_enable_handler(config, DD_CRASH_HANDLER_INPROCESS);
  has_crashpad =
      dd_crash_reporting_config_enable_handler(config, DD_CRASH_HANDLER_CRASHPAD);
  dd_crash_reporting_config_destroy(config);
#endif

  std::printf("inprocess=%d crashpad=%d\n", has_inprocess ? 1 : 0,
              has_crashpad ? 1 : 0);
  return 0;
}
