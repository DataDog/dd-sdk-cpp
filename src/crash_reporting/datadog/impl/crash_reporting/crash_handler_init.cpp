// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/crash_reporting/crash_handler_init.hpp"

#include <memory>
#include <mutex>

#include "datadog/impl/crash_reporting/types.hpp"

#ifndef WITH_DATADOG_INPROCESS_CRASH_HANDLER
#define WITH_DATADOG_INPROCESS_CRASH_HANDLER 0
#endif
#ifndef WITH_DATADOG_CRASHPAD_CRASH_HANDLER
#define WITH_DATADOG_CRASHPAD_CRASH_HANDLER 0
#endif

// Locating crashpad_handler requires std::filesystem, which the SDK otherwise doesn't
// use, so that code is compiled only along with the Crashpad handler
#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
#include <string>
#include <system_error>

#ifdef _WIN32
#include "datadog/impl/types/windows_headers.hpp"
#else
#include <limits.h>  // PATH_MAX
#include <unistd.h>  // readlink
#ifdef __APPLE__
#include <Security/SecTask.h>
#include <mach-o/dyld.h>  // _NSGetExecutablePath
#endif
#endif
#endif

namespace datadog::impl {

#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
/**
 * Returns the path to the executable that is currently running this code, or an empty
 * path if unable to resolve the executable path.
 */
static std::filesystem::path get_current_executable_path() {
  // NOLINTBEGIN(cppcoreguidelines-pro-bounds-array-to-pointer-decay)
#ifdef _WIN32
  wchar_t result[MAX_PATH];
  const DWORD length = ::GetModuleFileNameW(nullptr, result, MAX_PATH);
  if (length == 0 || length == MAX_PATH) {
    // Path unavailable, or truncated because it's longer than MAX_PATH
    return {};
  }
  return std::filesystem::path(result);
#elif defined(__APPLE__)
  char buf[PATH_MAX];
  uint32_t bufsize = PATH_MAX;
  if (_NSGetExecutablePath(buf, &bufsize) != 0) {
    // Path is longer than PATH_MAX
    return {};
  }
  return std::filesystem::path(buf);
#else
  char result[PATH_MAX];
  const ssize_t count = readlink("/proc/self/exe", result, PATH_MAX);
  if (count == -1) {
    // /proc unavailable
    return {};
  }
  return std::filesystem::path(std::string(result, static_cast<size_t>(count)));
#endif
  // NOLINTEND(cppcoreguidelines-pro-bounds-array-to-pointer-decay)
}

#endif  // WITH_DATADOG_CRASHPAD_CRASH_HANDLER

static CrashpadHandlerLookup find_crashpad_handler_at(
    std::string_view configured_exe_path
) {
#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
  const std::filesystem::path path = configured_exe_path.empty()
                                         ? GetDefaultCrashpadHandlerPath()
                                         : std::filesystem::path(configured_exe_path);
  if (path.empty()) {
    // Default path couldn't be resolved; nothing to check
    return CrashpadHandlerLookup{"", false};
  }

  // Crashpad builds compile as C++20, where u8string() returns std::u8string
  const std::u8string utf8_path = path.u8string();
  std::error_code ec;
  return CrashpadHandlerLookup{
      std::string(utf8_path.begin(), utf8_path.end()),
      std::filesystem::is_regular_file(path, ec),
  };
#else
  (void)configured_exe_path;
  return CrashpadHandlerLookup{"", false};
#endif
}

static bool is_running_in_app_sandbox() {
#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER && defined(__APPLE__)
  SecTaskRef task = SecTaskCreateFromSelf(kCFAllocatorDefault);
  if (!task) {
    // Unable to inspect our own entitlements; assume we're not sandboxed and let
    // Crashpad report any failure to launch its handler
    return false;
  }
  CFTypeRef value = SecTaskCopyValueForEntitlement(
      task, CFSTR("com.apple.security.app-sandbox"), nullptr
  );
  const bool sandboxed = value && CFGetTypeID(value) == CFBooleanGetTypeID() &&
                         CFBooleanGetValue(static_cast<CFBooleanRef>(value));
  if (value) {
    CFRelease(value);
  }
  CFRelease(task);
  return sandboxed;
#else
  return false;
#endif
}

bool IsCrashHandlerCompiled(CrashHandler handler) {
  constexpr bool IS_INPROCESS_COMPILED = WITH_DATADOG_INPROCESS_CRASH_HANDLER != 0;
  constexpr bool IS_CRASHPAD_COMPILED = WITH_DATADOG_CRASHPAD_CRASH_HANDLER != 0;
  switch (handler) {
    case CrashHandler::None:
      return true;
    case CrashHandler::Inprocess:
      return IS_INPROCESS_COMPILED;
    case CrashHandler::Crashpad:
      return IS_CRASHPAD_COMPILED;
    default:
      return false;
  }
}

#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
std::filesystem::path GetDefaultCrashpadHandlerPath() {
  const std::filesystem::path current_exe_path = get_current_executable_path();
  if (current_exe_path.empty()) {
    return {};
  }
#ifdef _WIN32
  return current_exe_path.parent_path() / "crashpad_handler.exe";
#else
  return current_exe_path.parent_path() / "crashpad_handler";
#endif
}
#endif  // WITH_DATADOG_CRASHPAD_CRASH_HANDLER

CrashHandlerEnvironment CrashHandlerEnvironment::GetCurrent() {
  return CrashHandlerEnvironment{
      IsCrashHandlerCompiled(CrashHandler::Inprocess),
      IsCrashHandlerCompiled(CrashHandler::Crashpad),
      find_crashpad_handler_at,
      is_running_in_app_sandbox,
  };
}

CrashHandler SelectCrashHandler(
    uint8_t enabled_handlers,
    std::string_view configured_exe_path,
    const CrashHandlerEnvironment& env,
    const DiagnosticLogger& logger
) {
  const bool crashpad_enabled =
      (enabled_handlers & CrashHandler_ToMask(CrashHandler::Crashpad)) != 0;
  const bool inprocess_enabled =
      (enabled_handlers & CrashHandler_ToMask(CrashHandler::Inprocess)) != 0;

  // Prefer Crashpad, checking whether it's usable only if the app enabled it. If it's
  // not usable, keep the reason, to be logged once we know whether there's a fallback.
  const char* crashpad_unusable_reason = nullptr;
  CrashpadHandlerLookup lookup{"", false};
  if (crashpad_enabled) {
    if (env.is_crashpad_compiled) {
      lookup = env.find_crashpad_handler(configured_exe_path);
    }
    if (!env.is_crashpad_compiled) {
      crashpad_unusable_reason =
          "not compiled into this SDK build (requires DD_CRASH_MODE=crashpad)";
    } else if (lookup.path.empty()) {
      crashpad_unusable_reason =
          "unable to resolve the application's executable path to find "
          "crashpad_handler; set its path with SetHandlerExePath";
    } else if (!lookup.exists) {
      crashpad_unusable_reason =
          "crashpad_handler executable not found; deploy it next to the application "
          "executable, or set its path with SetHandlerExePath";
    } else if (env.is_app_sandboxed()) {
      crashpad_unusable_reason =
          "the application runs in the macOS App Sandbox, which prevents launching "
          "crashpad_handler";
    } else {
      return CrashHandler::Crashpad;
    }
  }

  // Falling back from Crashpad to the in-process handler is expected when the app
  // enables both (e.g. for platforms where it doesn't deploy crashpad_handler), so it's
  // not a warning
  if (inprocess_enabled && env.is_inprocess_compiled) {
    if (crashpad_unusable_reason) {
      logger.Status(
          "Crashpad crash handler can't be used; using the in-process crash handler",
          {{"reason", std::string_view(crashpad_unusable_reason)},
           {"path", std::string_view(lookup.path)}}
      );
    }
    return CrashHandler::Inprocess;
  }

  // No enabled handler is usable: crashes in this process won't be reported
  if (crashpad_unusable_reason) {
    logger.Warning(
        "Crashpad crash handler can't be used, so crashes won't be detected",
        {{"reason", std::string_view(crashpad_unusable_reason)},
         {"path", std::string_view(lookup.path)}}
    );
  }
  if (inprocess_enabled) {
    logger.Warning(
        "In-process crash handler is enabled but not compiled into this SDK build "
        "(requires DD_CRASH_MODE=inprocess or crashpad), so crashes won't be detected"
    );
  }
  if (enabled_handlers == 0) {
    logger.Warning(
        "Crash Reporting has no crash handler enabled, so crashes won't be detected; "
        "enable one with CrashReportingConfig::EnableHandler"
    );
  }
  return CrashHandler::None;
}

/**
 * Process-global record of the crash handler installed by InitializeCrashHandlerOnce().
 * Guarded by a mutex since GetCrashHandlerStatus() may be called from any thread.
 */
struct CrashHandlerStatusRecord {
  std::mutex mutex;
  CrashHandlerStatus status{CrashHandler::None, false};
};

static CrashHandlerStatusRecord& get_status_record() {
  static CrashHandlerStatusRecord s_record;
  return s_record;
}

std::unique_ptr<ICrashHandler> CrashHandlerFactory::Create(CrashHandler handler) {
  switch (handler) {
    case CrashHandler::None:
      return CreateNoop();
#if WITH_DATADOG_INPROCESS_CRASH_HANDLER
    case CrashHandler::Inprocess:
      return CreateInprocess();
#endif
#if WITH_DATADOG_CRASHPAD_CRASH_HANDLER
    case CrashHandler::Crashpad:
      return CreateCrashpad();
#endif
    default:
      return nullptr;
  }
}

InitializedCrashHandler InitializeCrashHandler(
    CrashHandler which,
    const std::function<std::unique_ptr<ICrashHandler>(CrashHandler)>& create,
    const DiagnosticLogger& logger,
    IFilesystem& fs,
    const StoragePath& crash_storage_dir_path,
    std::string_view helper_exe_path,
    std::string_view upload_origin,
    std::string_view client_token
) {
  const auto initialize = [&](ICrashHandler& handler) {
    return handler.Initialize(
        logger, fs, crash_storage_dir_path, helper_exe_path, upload_origin, client_token
    );
  };

  // Create and initialize the selected handler: this is the point where we actually
  // register signal handlers, launch helper processes, etc.
  if (which != CrashHandler::None) {
    std::unique_ptr<ICrashHandler> handler = create(which);
    if (!handler) {
      logger.Error(
          "Failed to create crash handler",
          {{"handler", std::string_view(CrashHandler_ToString(which))}}
      );
    } else if (initialize(*handler)) {
      return InitializedCrashHandler{std::move(handler), {which, true}};
    } else {
      logger.Error(
          "Failed to initialize crash handler; crashes won't be detected",
          {{"handler", std::string_view(CrashHandler_ToString(which))}}
      );
    }
  }

  // No handler was selected, or the selected handler failed: install the no-op handler
  // so the Crash Reporting feature still uploads crash reports from previous processes.
  // There's no fallback to another handler, since a failed handler may have left
  // process state (signal handlers, child processes) partially modified.
  std::unique_ptr<ICrashHandler> noop = CrashHandlerFactory::CreateNoop();
  initialize(*noop);
  return InitializedCrashHandler{std::move(noop), {which, false}};
}

ICrashHandler* InitializeCrashHandlerOnce(
    uint8_t enabled_handlers,
    DiagnosticLogger logger,
    IFilesystem& fs,
    const StoragePath& crash_storage_dir_path,
    std::string_view helper_exe_path,
    std::string_view upload_origin,
    std::string_view client_token
) {
  // Establish an ICrashHandler singleton: once initialized, this value will live for
  // the lifetime of the process, entirely decoupled from any SDK state. Upon a clean
  // process exit, ~ICrashHandler() will be invoked.
  static std::unique_ptr<ICrashHandler> s_handler;

  // Result value: remains null except on the first call
  ICrashHandler* result = nullptr;

  // Make exactly one attempt to select, create, and initialize an ICrashHandler, the
  // first time this function is called
  static std::once_flag s_flag;
  std::call_once(s_flag, [&] {
    const CrashHandler which = SelectCrashHandler(
        enabled_handlers, helper_exe_path, CrashHandlerEnvironment::GetCurrent(), logger
    );
    InitializedCrashHandler initialized = InitializeCrashHandler(
        which,
        CrashHandlerFactory::Create,
        logger,
        fs,
        crash_storage_dir_path,
        helper_exe_path,
        upload_origin,
        client_token
    );

    // Record the outcome for GetCrashHandlerStatus()
    CrashHandlerStatusRecord& record = get_status_record();
    {
      const std::lock_guard<std::mutex> lock(record.mutex);
      record.status = initialized.status;
    }

    // Install our handler into the process-global unique_ptr, and populate the result
    // value so we'll return a valid ICrashHandler* to the caller
    s_handler = std::move(initialized.handler);
    result = s_handler.get();
  });

  // On the first call, return a raw pointer to the global ICrashHandler*, allowing it
  // to be installed into a CrashReporting feature implementation, endowing that
  // CrashReporting instance with the sole responsibility for handling crashes. In all
  // other cases, return null, indicating that any CrashReporting instance being
  // initialized should remain inert.
  return result;
}

CrashHandlerStatus GetCrashHandlerStatus() {
  CrashHandlerStatusRecord& record = get_status_record();
  const std::lock_guard<std::mutex> lock(record.mutex);
  return record.status;
}

}  // namespace datadog::impl
