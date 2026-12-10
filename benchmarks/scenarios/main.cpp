// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

// The scenarios binary. Every scenario binary implements the same command line, so that
// tools/benchmark can run any of them:
//
//   <binary> --list
//     Prints the name of each scenario, one per line.
//
//   <binary> --scenario NAME [--baseline] [--callgrind] [--param KEY=VALUE ...]
//             --endpoint URL --storage DIR --out FILE
//     Runs one scenario and writes its result to FILE as JSON:
//
//     {"scenario": "logging", "baseline": false,
//      "params": {"count": 1000, "idle_ms": 5000},
//      "metrics": {"cpu_time": 63276000, "usage.cpu_time": 29798000, ...},
//      "error": "..."}
//
//     `params` holds every parameter of the scenario, including defaults. A metric
//     named `phase.metric` is the amount used during one phase of the run (see
//     scenarios/run.hpp). `error` is present only if the run failed. Durations are in
//     nanoseconds, sizes in bytes. Arguments are interpreted as UTF-8.
//
//     With --callgrind, the scenario uses its smaller defaults for running under
//     Callgrind (see Scenario::callgrind_params), which --param values still override.
//     Run under Callgrind, the binary also writes a profile dump per phase (see
//     scenarios/run.hpp), with or without --callgrind.
//
// Exits with 0 on success, 1 if the scenario failed (FILE is still written), and 2 if
// the arguments are invalid.

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW; must follow windows.h
// clang-format on
#endif

#include "scenarios/run.hpp"
#include "scenarios/scenario.hpp"

// The benchmarks are only meaningful in an optimized build. The top-level
// CMakeLists.txt rejects other build types at configure time; this catches a
// multi-config generator building an unoptimized config.
#ifdef WITH_DATADOG_BENCHMARKS_UNOPTIMIZED
#error "Benchmarks must be built in the Release or RelWithDebInfo configuration"
#endif

using namespace datadog::scenarios;

static const int EXIT_SCENARIO_FAILED = 1;
static const int EXIT_USAGE = 2;

static const char* const USAGE =
    "usage: scenarios --list\n"
    "       scenarios --scenario NAME [--baseline] [--callgrind]\n"
    "                 [--param KEY=VALUE ...]\n"
    "                 --endpoint URL --storage DIR --out FILE\n";

struct Args {
  bool list = false;
  bool baseline = false;
  bool callgrind = false;
  std::string scenario;
  std::map<std::string, std::string> params;
  std::string endpoint;
  std::string storage_path;
  std::string out_path;
};

static int usage_error(std::string_view message) {
  std::cerr << "error: " << message << "\n" << USAGE;
  return EXIT_USAGE;
}

#if defined(_WIN32)
static std::string utf8_from_wide(const wchar_t* wide) {
  const int size =
      WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) {
    return {};
  }
  std::string utf8(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8.data(), size, nullptr, nullptr);
  utf8.resize(static_cast<size_t>(size - 1));
  return utf8;
}
#endif

/**
 * Returns the command-line arguments, excluding the program name, as UTF-8. On Windows,
 * `argv` is in the active code page, which can't represent every path, so the
 * arguments are read from the UTF-16 command line instead.
 */
static std::vector<std::string> utf8_args(int argc, char** argv) {
#if defined(_WIN32)
  (void)argc;
  (void)argv;
  int wide_argc = 0;
  wchar_t** wide_argv = CommandLineToArgvW(GetCommandLineW(), &wide_argc);
  std::vector<std::string> args;

  // The command line couldn't be parsed, e.g. for lack of memory; with no arguments,
  // the caller reports a usage error
  if (wide_argv == nullptr) {
    return args;
  }
  for (int i = 1; i < wide_argc; ++i) {
    args.push_back(utf8_from_wide(wide_argv[i]));
  }
  LocalFree(wide_argv);
  return args;
#else
  return std::vector<std::string>(argv + 1, argv + argc);
#endif
}

/**
 * Returns the path named by the UTF-8 string `utf8`. On Windows, constructing a path
 * from a std::string would interpret it in the active code page instead.
 */
static std::filesystem::path path_from_utf8(const std::string& utf8) {
#if defined(_WIN32)
  const int size = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0
  );
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), size
  );
  return std::filesystem::path(wide);
#else
  return std::filesystem::path(utf8);
#endif
}

/**
 * Parses the command-line arguments `argv` (as UTF-8, excluding the program name) into
 * `args`. On success, returns 0. On failure, prints the problem and usage, and returns
 * EXIT_USAGE.
 */
static int parse_args(const std::vector<std::string>& argv, Args& args) {
  const size_t argc = argv.size();
  for (size_t i = 0; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--list") {
      args.list = true;
      continue;
    }
    if (arg == "--baseline") {
      args.baseline = true;
      continue;
    }
    if (arg == "--callgrind") {
      args.callgrind = true;
      continue;
    }

    // Every other option takes a value
    if (i + 1 >= argc) {
      return usage_error("missing value for " + std::string(arg));
    }
    const std::string value = argv[++i];
    if (arg == "--scenario") {
      args.scenario = value;
    } else if (arg == "--endpoint") {
      args.endpoint = value;
    } else if (arg == "--storage") {
      args.storage_path = value;
    } else if (arg == "--out") {
      args.out_path = value;
    } else if (arg == "--param") {
      const size_t equals = value.find('=');

      // A parameter needs both a name and a value
      if (equals == std::string::npos || equals == 0) {
        return usage_error("expected --param KEY=VALUE, got '" + value + "'");
      }
      args.params[value.substr(0, equals)] = value.substr(equals + 1);
    } else {
      return usage_error("unrecognized argument '" + std::string(arg) + "'");
    }
  }

  if (args.list) {
    return 0;
  }
  if (args.scenario.empty() || args.endpoint.empty() || args.storage_path.empty() ||
      args.out_path.empty()) {
    return usage_error("--scenario, --endpoint, --storage, and --out are required");
  }
  return 0;
}

/**
 * Combines the scenario's defaults, and those of COMMON_PARAMS, with the parameters
 * given on the command line, into `out_params`. If `callgrind` is true, the defaults
 * for running under Callgrind (COMMON_CALLGRIND_PARAMS and the scenario's
 * `callgrind_params`) replace the usual ones first. On success, returns 0. On failure
 * (an unknown parameter or a value that isn't an integer), prints the problem and
 * returns EXIT_USAGE.
 */
static int resolve_params(
    const Scenario& scenario,
    bool callgrind,
    const std::map<std::string, std::string>& overrides,
    std::map<std::string, int64_t>& out_params
) {
  out_params = scenario.default_params;
  out_params.insert(COMMON_PARAMS.begin(), COMMON_PARAMS.end());
  if (callgrind) {
    for (const auto* callgrind_params :
         {&COMMON_CALLGRIND_PARAMS, &scenario.callgrind_params}) {
      for (const auto& [name, value] : *callgrind_params) {
        // A Callgrind default for a parameter that the scenario doesn't have would
        // never be read
        const auto it = out_params.find(name);
        if (it == out_params.end()) {
          return usage_error(
              "scenario '" + std::string(scenario.name) +
              "' has a Callgrind default for unknown parameter '" + name + "'"
          );
        }
        it->second = value;
      }
    }
  }
  for (const auto& [name, text] : overrides) {
    // Reject parameters the scenario doesn't use, so that a typo doesn't silently run
    // the default workload
    const auto it = out_params.find(name);
    if (it == out_params.end()) {
      return usage_error(
          "scenario '" + std::string(scenario.name) + "' has no parameter '" + name +
          "'"
      );
    }

    int64_t value = 0;
    const char* const text_end = text.data() + text.size();
    const auto [parsed_end, ec] = std::from_chars(text.data(), text_end, value);

    // Every parameter is an integer
    if (ec != std::errc() || parsed_end != text_end) {
      return usage_error(
          "parameter '" + name + "' must be an integer, got '" + text + "'"
      );
    }
    it->second = value;
  }
  return 0;
}

static std::string json_string(std::string_view value) {
  std::string out = "\"";
  for (const char c : value) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
          out += escaped;
        } else {
          out += c;
        }
    }
  }
  return out + "\"";
}

static std::string json_number(double value) {
  // JSON has no representation for NaN or infinity
  if (!std::isfinite(value)) {
    return "null";
  }
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.17g", value);
  return buffer;
}

static std::string format_result(const Scenario& scenario, const ScenarioContext& ctx) {
  std::ostringstream out;
  out << "{\"scenario\": " << json_string(scenario.name)
      << ", \"baseline\": " << (ctx.baseline ? "true" : "false") << ", \"params\": {";
  const char* separator = "";
  for (const auto& [name, value] : ctx.params) {
    out << separator << json_string(name) << ": " << value;
    separator = ", ";
  }
  out << "}, \"metrics\": {";
  separator = "";
  for (const auto& [name, value] : ctx.metrics) {
    out << separator << json_string(name) << ": " << json_number(value);
    separator = ", ";
  }
  out << "}";
  if (!ctx.error.empty()) {
    out << ", \"error\": " << json_string(ctx.error);
  }
  out << "}\n";
  return out.str();
}

int main(int argc, char** argv) {
  Args args;
  if (const int result = parse_args(utf8_args(argc, argv), args); result != 0) {
    return result;
  }

  if (args.list) {
    for (const Scenario& scenario : AllScenarios()) {
      std::cout << scenario.name << "\n";
    }
    return 0;
  }

  const Scenario* scenario = nullptr;
  for (const Scenario& candidate : AllScenarios()) {
    if (args.scenario == candidate.name) {
      scenario = &candidate;
    }
  }

  // There's no scenario to run
  if (scenario == nullptr) {
    return usage_error("unknown scenario '" + args.scenario + "'");
  }

  ScenarioContext ctx;
  ctx.baseline = args.baseline;
  ctx.endpoint = args.endpoint;
  ctx.storage_path = args.storage_path;
  if (const int result =
          resolve_params(*scenario, args.callgrind, args.params, ctx.params);
      result != 0) {
    return result;
  }

  bool succeeded = false;
  ctx.metrics["wall_time"] =
      MeasureNs([&] { succeeded = RunScenario(*scenario, ctx); });

  std::ofstream out_file(
      path_from_utf8(args.out_path), std::ios::binary | std::ios::trunc
  );
  out_file << format_result(*scenario, ctx);
  out_file.close();

  // The runner can't see the result without the file, so report the failure here
  if (!out_file) {
    std::cerr << "error: unable to write " << args.out_path << "\n";
    return EXIT_SCENARIO_FAILED;
  }
  return succeeded ? 0 : EXIT_SCENARIO_FAILED;
}
