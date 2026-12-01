// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <algorithm>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "datadog/core.h"
#include "datadog/logging.h"

#include "datadog/c/network_adapter_glue.hpp"
#include "datadog/impl/core/platform/system_info.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#include "support/catch.hpp"
#include "support/core.hpp"
#include "support/diagnostics.hpp"
#include "support/filesystem.hpp"
#include "support/json_validation.hpp"
#include "support/tempdir.hpp"

TEST_CASE("dd_core user info null safety", "[unit][core][c-api]") {
  SECTION("M safely do nothing W core is null") {
    dd_attribute_t extra = dd_attribute_object(1);
    dd_core_set_user_info(nullptr, "id", "name", "email@example.com", &extra);
    dd_core_add_user_extra_info(nullptr, &extra);
    dd_core_clear_user_info(nullptr);
    dd_attribute_free(&extra);
  }

  SECTION("M safely do nothing W all input values are null") {
    // Given a valid dd_core_t
    auto test = CoreTestHarness::Init();
    dd_core_t* core = CoreTestHarness::WrapForC(test);

    // When we call dd_core_set_user_info and pass NULL for all arguments
    dd_core_set_user_info(core, nullptr, nullptr, nullptr, nullptr);

    // Then nothing crashes, and the call is handled as a no-op, equivalent to if we'd
    // called `dd_core_set_user_info(core, "", "", "", dd_attribute_null())`

    // Cleanup
    dd_core_destroy(core);
  }
}

TEST_CASE("dd_core null safety", "[unit][core][c-api]") {
  SECTION("M safely do nothing W target object is null") {
    REQUIRE(dd_core_create(nullptr, DD_TRACKING_CONSENT_PENDING) == nullptr);
    dd_core_destroy(nullptr);
    REQUIRE(
        dd_core_create_network_adapter(
            nullptr, DD_TRACE_INJECTION_POLICY_ALL, 50.0F, nullptr
        ) == nullptr
    );
    dd_network_adapter_destroy(nullptr);

    dd_core_set_tracking_consent(nullptr, DD_TRACKING_CONSENT_GRANTED);
    REQUIRE(dd_core_start(nullptr) == false);
    dd_core_stop(nullptr);
    dd_core_internal_flush_work(nullptr);
  }
}

TEST_CASE("dd_core_create_network_adapter", "[unit][core][tracing][c-api]") {
  auto test = CoreTestHarness::Init();
  std::unique_ptr<dd_core_t, decltype(&dd_core_destroy)> core(
      CoreTestHarness::WrapForC(test), dd_core_destroy
  );
  using AdapterPtr =
      std::unique_ptr<dd_network_adapter_t, decltype(&dd_network_adapter_destroy)>;
  AdapterPtr adapter(
      dd_core_create_network_adapter(
          core.get(), DD_TRACE_INJECTION_POLICY_ALL, 50.0F, nullptr
      ),
      dd_network_adapter_destroy
  );
  REQUIRE(adapter);
  REQUIRE(adapter->impl);

  SECTION("M create distinct adapters W custom hosts supplied") {
    const dd_first_party_host_t entries[] = {
        {"example.com", DD_TRACING_HEADER_TYPES_TRACE_CONTEXT}
    };
    const dd_first_party_hosts_t hosts{entries, 1};
    AdapterPtr custom_adapter(
        dd_core_create_network_adapter(
            core.get(), DD_TRACE_INJECTION_POLICY_SAMPLED, 75.0F, &hosts
        ),
        dd_network_adapter_destroy
    );
    REQUIRE(custom_adapter);
    REQUIRE(custom_adapter->impl);
    REQUIRE(custom_adapter->impl != adapter->impl);
  }

  SECTION("M create an adapter W custom hosts are explicitly empty") {
    const dd_first_party_hosts_t hosts{nullptr, 0};
    AdapterPtr custom_adapter(
        dd_core_create_network_adapter(
            core.get(), DD_TRACE_INJECTION_POLICY_ALL, 50.0F, &hosts
        ),
        dd_network_adapter_destroy
    );
    REQUIRE(custom_adapter);
    REQUIRE(custom_adapter->impl);
  }

  SECTION("M return null W Core has no implementation") {
    core->impl.reset();
    REQUIRE(
        dd_core_create_network_adapter(
            core.get(), DD_TRACE_INJECTION_POLICY_ALL, 50.0F, nullptr
        ) == nullptr
    );
  }

  SECTION("M release the implementation W adapter is destroyed after Core") {
    std::weak_ptr<datadog::impl::NetworkAdapter> impl = adapter->impl;
    core.reset();
    REQUIRE(!impl.expired());
    adapter.reset();
    REQUIRE(impl.expired());
  }
}

TEST_CASE("dd_core_config first-party hosts", "[unit][core][tracing][c-api]") {
  std::unique_ptr<dd_core_config_t, decltype(&dd_core_config_destroy)> config(
      dd_core_config_create("token", "service", "env"), dd_core_config_destroy
  );
  REQUIRE(config);
  const dd_first_party_host_t entries[] = {
      {"example.com", DD_TRACING_HEADER_TYPES_B3},
      {"example.org", DD_TRACING_HEADER_TYPES_DEFAULT}
  };
  const dd_first_party_hosts_t hosts{entries, 2};
  auto check_copy = [](const dd_first_party_hosts_t& input,
                       const FirstPartyHosts& copy) {
    const auto& copied_entries = CoreTestHarness::GetFirstPartyHostEntries(copy);

    REQUIRE(copied_entries.size() == input.count);

    if (copied_entries.size() != 0) {
      REQUIRE(
          static_cast<const void*>(copied_entries.data()) !=
          static_cast<const void*>(input.entries)
      );
    }

    for (size_t i = 0; i < input.count; ++i) {
      REQUIRE(copied_entries[i].host == input.entries[i].host);
      REQUIRE(
          static_cast<dd_tracing_header_types_t>(copied_entries[i].header_types) ==
          input.entries[i].header_types
      );
      REQUIRE(
          static_cast<const void*>(copied_entries[i].host.data()) !=
          static_cast<const void*>(input.entries[i].host)
      );
    }
  };

  SECTION("M leave hosts unset W setter is not called") {
    REQUIRE_FALSE(CoreTestHarness::GetFirstPartyHosts(config->config).has_value());
  }

  SECTION("M store hosts and header types W setter is called") {
    dd_core_config_set_first_party_hosts(config.get(), &hosts);
    const auto& config_fph_optional =
        CoreTestHarness::GetFirstPartyHosts(config->config);
    REQUIRE(config_fph_optional.has_value());
    check_copy(hosts, *config_fph_optional);
  }

  SECTION("M replace the entries W hosts are set multiple times") {
    const dd_first_party_host_t new_entries[] = {
        {"test.com", DD_TRACING_HEADER_TYPES_B3_MULTI}
    };
    const dd_first_party_hosts_t new_hosts{new_entries, 1};

    dd_core_config_set_first_party_hosts(config.get(), &hosts);
    dd_core_config_set_first_party_hosts(config.get(), &new_hosts);

    const auto& config_fph_optional =
        CoreTestHarness::GetFirstPartyHosts(config->config);
    REQUIRE(config_fph_optional.has_value());
    check_copy(new_hosts, *config_fph_optional);
  }

  SECTION("M clear the entries W hosts are explicitly empty") {
    const dd_first_party_hosts_t empty_host_lists[] = {{nullptr, 0}, {entries, 0}};
    for (const auto& empty_hosts : empty_host_lists) {
      CAPTURE(empty_hosts.entries == nullptr);
      dd_core_config_set_first_party_hosts(config.get(), &hosts);
      dd_core_config_set_first_party_hosts(config.get(), &empty_hosts);

      const auto& config_fph_optional =
          CoreTestHarness::GetFirstPartyHosts(config->config);
      REQUIRE(config_fph_optional.has_value());
      check_copy(empty_hosts, *config_fph_optional);
    }
  }

  SECTION("M clear the entries W hosts pointer is null") {
    dd_core_config_set_first_party_hosts(config.get(), &hosts);
    dd_core_config_set_first_party_hosts(config.get(), nullptr);

    const auto& config_fph_optional =
        CoreTestHarness::GetFirstPartyHosts(config->config);
    REQUIRE(config_fph_optional.has_value());
    REQUIRE(CoreTestHarness::GetFirstPartyHostEntries(*config_fph_optional).empty());
  }
}

TEST_CASE("dd_core_internal_flush_work", "[unit][core][c-api]") {
  const std::string granted_dir = "app/.datadog/main/12345/logs/v1";

  // Given a core with the logging feature registered, and a logger
  auto test = CoreTestHarness::Init(/*flush_http_requests=*/false);
  dd_core_t* core = CoreTestHarness::WrapForC(test);
  dd_logging_t* logging = dd_logging_init(core);
  dd_logger_t* logger = dd_logger_create(logging, nullptr);

  SECTION("M write a pending log event to disk W called on a started core") {
    // When we start the core, log a message, and flush work
    REQUIRE(dd_core_start(core));
    dd_logger_info(logger, "hello", nullptr, nullptr);
    dd_core_internal_flush_work(core);

    // Then the log event is on disk while the core is still running, and nothing has
    // been uploaded
    REQUIRE(test.fs.Ls(granted_dir).size() == 1);
    REQUIRE(test.client.requests.empty());
    dd_core_stop(core);
  }

  SECTION("M return W called with no pending work") {
    // When we start the core and flush work twice without logging anything
    REQUIRE(dd_core_start(core));
    dd_core_internal_flush_work(core);
    dd_core_internal_flush_work(core);

    // Then both calls return, and no events have been written
    REQUIRE(test.fs.Ls(granted_dir).empty());
    dd_core_stop(core);
  }

  SECTION("M return W core is not started") {
    // When we flush work before starting the core, then it returns
    dd_core_internal_flush_work(core);
  }

  SECTION("M return W core has been stopped") {
    // When we flush work after stopping the core, then it returns
    REQUIRE(dd_core_start(core));
    dd_core_stop(core);
    dd_core_internal_flush_work(core);
  }

  // Cleanup
  dd_logger_destroy(logger);
  dd_logging_destroy(logging);
  dd_core_destroy(core);
}

TEST_CASE("dd_core_config validation", "[unit][core][c-api][writes-to-cwd-datadog]") {
  // Capture diagnostic messages that would be printed to stderr by default
  DiagnosticMessageBuffer diagnostics;

  SECTION(
      "M accept config but print application-storage-path warning W initialized with "
      "required values"
  ) {
    // Given a config struct that's been initialized with the bare-minimum set of
    // values, without an explicit application storage path being configured
    dd_core_config_t* config =
        dd_core_config_create("my-client-token", "my-service", "my-env");
    diagnostics.ConfigureC(config);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then we get a valid dd_core_t
    REQUIRE(core != nullptr);
    dd_core_destroy(core);

    // And a single warning is emitted to let us know that the default behavior of
    // writing events to $PWD/.datadog is inadvisable
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.warning.size() == 1);
    REQUIRE(
        diagnostics.warning[0] ==
        "Events will be stored within .datadog/ in the current working directory: "
        "application should call SetApplicationStoragePath to specify a suitable "
        "application-specific directory where .datadog/ can be created"
    );

    // And we find that a .datadog/main/<pid>/ directory was populated anyway, which we
    // clean up to keep the working directory clean
    PruneDotDatadogDir();
  }

  SECTION(
      "M accept config w/o warning W initialized with required values and "
      "dd_core_config_set_application_storage_path called"
  ) {
    // Given a config struct that's been initialized with the bare-minimum set of
    // values, with an application storage path explicitly configured
    dd_core_config_t* config =
        dd_core_config_create("my-client-token", "my-service", "my-env");
    dd_core_config_set_application_storage_path(config, ".");
    diagnostics.ConfigureC(config);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then we get a valid dd_core_t
    REQUIRE(core != nullptr);
    dd_core_destroy(core);

    // And no diagnostic warnings/errors are emitted
    REQUIRE(diagnostics.TotalSize() == 0);

    // And we find (and remove) a .datadog/main/<pid>/ directory
    PruneDotDatadogDir();
  }

  SECTION("M reject config W client_token is missing") {
    // Given a config that's missing a client_token value
    dd_core_config_t* config = dd_core_config_create("", "my-service", "my-env");
    diagnostics.ConfigureC(config);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then we get null
    REQUIRE(core == nullptr);

    // And we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'client_token' "
        "value in the core config"
    );
  }

  SECTION("M reject config W service is missing") {
    // Given a config that's missing a service value
    dd_core_config_t* config = dd_core_config_create("my-client-token", "", "my-env");
    diagnostics.ConfigureC(config);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then we get null
    REQUIRE(core == nullptr);

    // And we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'service' "
        "value in the core config"
    );
  }

  SECTION("M reject config W env is missing") {
    // Given a config that's missing an env value
    dd_core_config_t* config =
        dd_core_config_create("my-client-token", "my-service", "");
    diagnostics.ConfigureC(config);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then we get null
    REQUIRE(core == nullptr);

    // And we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'env' value in "
        "the core config"
    );
  }
}

TEST_CASE("dd_core application storage path", "[unit][core][c-api]") {
  // These tests use actual filesystem operations (in conjunction with TempDirectory)
  // to validate that the SDK writes events to the appropriate directory as configured.
  // We set up the SDK with logging, then produce a log event, then exit without
  // uploading any events; and then we assert that we got the expected set of filesystem
  // modifications and diagnostic output.
  struct TestParams {
    std::string_view name;
    std::function<dd_tracking_consent_t(dd_core_config_t*, TempDirectory&)> setup_func;
    std::function<void(bool, const DiagnosticMessageBuffer&, TempDirectory&)>
        assert_func;
  };
  std::vector<TestParams> tests = {
      {"M create new .datadog subdir and write events to it W storage path is tmpdir "
       "and no .datadog subdir exists {pending consent}",
       [](dd_core_config_t* config, TempDirectory& tmpdir) {
         // When we configure the SDK to use our temp directory for storage, without
         // explicitly setting tracking consent
         dd_core_config_set_application_storage_path(config, tmpdir.path.c_str());
         return DD_TRACKING_CONSENT_PENDING;
       },
       [](bool started,
          const DiagnosticMessageBuffer& diagnostics,
          TempDirectory& tmpdir) {
         // Then the SDK should start properly
         REQUIRE(started);

         // And it should produce no diagnostic errors
         REQUIRE(diagnostics.warning.empty());
         REQUIRE(diagnostics.error.empty());

         // And it should have created a $tmpdir/.datadog subdirectory and written our
         // single log event to a batch file in the appropriate feature/consent subdir
         const std::string path =
             ".datadog/main/" + GetPidString() + "/logs/intermediate-v1";
         REQUIRE(tmpdir.DirectoryExists(path));
         auto filenames = tmpdir.ReadDirectoryContents(path);
         REQUIRE(filenames.size() == 1);

         // And that file should contain the text of our log message
         auto file = tmpdir.ReadFileContents(path + "/" + filenames[0]);
         REQUIRE(file.find("hello") != std::string::npos);
       }},

      {"M create new .datadog subdir and write events to it W storage path is tmpdir "
       "and no .datadog subdir exists {granted consent}",
       [](dd_core_config_t* config, TempDirectory& tmpdir) {
         // When we configure the SDK to use our temp directory for storage, and we set
         // our initial tracking consent to 'granted'
         dd_core_config_set_application_storage_path(config, tmpdir.path.c_str());
         return DD_TRACKING_CONSENT_GRANTED;
       },
       [](bool started,
          const DiagnosticMessageBuffer& diagnostics,
          TempDirectory& tmpdir) {
         // Then the SDK should start properly
         REQUIRE(started);

         // And it should produce no diagnostic errors
         REQUIRE(diagnostics.warning.empty());
         REQUIRE(diagnostics.error.empty());

         // And it should have created a $tmpdir/.datadog subdirectory and written our
         // single log event to a batch file in the appropriate feature/consent subdir
         const std::string path = ".datadog/main/" + GetPidString() + "/logs/v1";
         REQUIRE(tmpdir.DirectoryExists(path));
         auto filenames = tmpdir.ReadDirectoryContents(path);
         REQUIRE(filenames.size() == 1);

         // And that file should contain the text of our log message
         auto file = tmpdir.ReadFileContents(path + "/" + filenames[0]);
         REQUIRE(file.find("hello") != std::string::npos);
       }},

      {"M use existing .datadog subdir W storage path is tmpdir and tmpdir/.datadog "
       "exists",
       [](dd_core_config_t* config, TempDirectory& tmpdir) {
         // When we create an existing .datadog/ subdirectory within tmpdir
         tmpdir.Mkdirs(".datadog");
         REQUIRE(tmpdir.DirectoryExists(".datadog"));

         // And we configure the SDK to use our temp directory for storage, and we set
         // our initial tracking consent to 'granted'
         dd_core_config_set_application_storage_path(config, tmpdir.path.c_str());
         return DD_TRACKING_CONSENT_GRANTED;
       },
       [](bool started,
          const DiagnosticMessageBuffer& diagnostics,
          TempDirectory& tmpdir) {
         // Then the SDK should start properly
         REQUIRE(started);

         // And it should produce no diagnostic errors
         REQUIRE(diagnostics.warning.empty());
         REQUIRE(diagnostics.error.empty());

         // And it should have created logs/v1 within the existing $tmpdir/.datadog
         // directory and written our single log event to a batch file there
         const std::string path = ".datadog/main/" + GetPidString() + "/logs/v1";
         REQUIRE(tmpdir.DirectoryExists(path));
         auto filenames = tmpdir.ReadDirectoryContents(path);
         REQUIRE(filenames.size() == 1);

         // And that file should contain the text of our log message
         auto file = tmpdir.ReadFileContents(path + "/" + filenames[0]);
         REQUIRE(file.find("hello") != std::string::npos);
       }},

      {"M fail with error on SDK start W storage path is tmpdir and tmpdir/.datadog "
       "can not be created due to existing file at that path",
       [](dd_core_config_t* config, TempDirectory& tmpdir) {
         // When we create an existing .datadog *file* within tmpdir, preventing a root
         // storage directory from being created on SDK start
         tmpdir.WriteFile(".datadog", "oh no, conflict");
         REQUIRE(tmpdir.FileExists(".datadog"));
         REQUIRE(!tmpdir.DirectoryExists(".datadog"));

         // And we configure the SDK to use our temp directory for storage
         dd_core_config_set_application_storage_path(config, tmpdir.path.c_str());
         return DD_TRACKING_CONSENT_PENDING;
       },
       [](bool started,
          const DiagnosticMessageBuffer& diagnostics,
          TempDirectory& tmpdir) {
         // Then the SDK should fail to start, as it can't initialize the root storage
         // directory
         REQUIRE(!started);

         // And it should produce diagnostic errors describing the problem
         REQUIRE(diagnostics.warning.empty());
         REQUIRE(diagnostics.error.size() == 2);
         REQUIRE(diagnostics.error[0].find("AlreadyExists") != std::string::npos);
         REQUIRE(
             diagnostics.error[1] ==
             "Core initialization failed: could not initialize SDK storage"
         );

         // And our storage directory should remain unchanged
         REQUIRE(!tmpdir.DirectoryExists(".datadog/logs"));
         REQUIRE(tmpdir.FileExists(".datadog"));
       }},

      {"M fail with error on SDK start W storage path is nonexistent directory",
       [](dd_core_config_t* config, TempDirectory& tmpdir) {
         // When we configure the SDK to use a nonexistent directory for storage
         auto nonexistent_path = std::filesystem::path(tmpdir.path) / "nonexistent-dir";
         dd_core_config_set_application_storage_path(
             config, nonexistent_path.string().c_str()
         );
         return DD_TRACKING_CONSENT_PENDING;
       },
       [](bool started,
          const DiagnosticMessageBuffer& diagnostics,
          TempDirectory& tmpdir) {
         // Then the SDK should fail to start, as it can't initialize the root storage
         // directory
         REQUIRE(!started);

         // And it should produce diagnostic errors describing the problem
         REQUIRE(diagnostics.warning.empty());
         REQUIRE(diagnostics.error.size() == 2);
         REQUIRE(diagnostics.error[0].find("DoesNotExist") != std::string::npos);
         REQUIRE(
             diagnostics.error[1] ==
             "Core initialization failed: could not initialize SDK storage"
         );

         // And our temp directory should remain unchanged
         REQUIRE(!tmpdir.DirectoryExists("nonexistent-dir"));
       }},
  };

  for (const auto& tt : tests) {
    DYNAMIC_SECTION(tt.name) {
      // Given a temporary directory that we can use for transient storage
      TempDirectory tmpdir;

      // And an SDK configuration with all required values for normal operation
      dd_core_config_t* config =
          dd_core_config_create("my-client-token", "my-service", "my-env");
      DiagnosticMessageBuffer diagnostics;
      diagnostics.ConfigureC(config);

      // When we configure the application storage path used by this test case
      const dd_tracking_consent_t tracking_consent = tt.setup_func(config, tmpdir);

      // And then we register logging, create a logger, and attempt to start the core
      dd_core_t* core = dd_core_create(config, tracking_consent);
      dd_core_config_destroy(config);
      dd_logging_t* logging = dd_logging_init(core);
      dd_logger_t* logger = dd_logger_create(logging, NULL);
      const bool started = dd_core_start(core);

      // Next, assuming the core was started: When we emit a single log message and stop
      // the core, which should result in a single event being generated and flushed to
      // disk (log calls produce events synchronously, and stopping the core drains the
      // storage queue)
      if (started) {
        dd_logger_info(logger, "hello", nullptr, nullptr);
        dd_core_stop(core);
      }

      // Then our test case's assert function validates the expected results for:
      // - Whether the SDK started successfully
      // - What diagnostic errors were emitted, if any
      // - What changes were made to the filesystem (in our temp directory), if any
      tt.assert_func(started, diagnostics, tmpdir);

      // Cleanup
      dd_logger_destroy(logger);
      dd_logging_destroy(logging);
      dd_core_destroy(core);
    }
  }
}

TEST_CASE(
    "dd_core_config_internal_set_source / dd_core_config_internal_set_sdk_version",
    "[unit][core][c-api]"
) {
  SECTION("M apply source override W dd_core_config_internal_set_source called") {
    // Given a config with a source override
    dd_core_config_t* config = dd_core_config_create("token", "service", "env");
    dd_core_config_set_application_storage_path(config, ".");
    dd_core_config_internal_set_source(config, "unity");

    // When we create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then the core is valid
    REQUIRE(core != nullptr);
    dd_core_destroy(core);
  }

  SECTION(
      "M overwrite existing value W dd_core_config_internal_set_source called twice"
  ) {
    dd_core_config_t* config = dd_core_config_create("token", "service", "env");
    dd_core_config_internal_set_source(config, "unity");
    dd_core_config_internal_set_source(config, "flutter");

    // The second call should silently overwrite the first; creation should succeed
    dd_core_config_set_application_storage_path(config, ".");
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);
    REQUIRE(core != nullptr);
    dd_core_destroy(core);
  }
}

TEST_CASE(
    "dd_core_config_internal_set_source / dd_core_config_internal_set_sdk_version in "
    "network requests",
    "[unit][core][c-api]"
) {
  SECTION("M use overridden source in request URL and headers W source set") {
    // Given a core configured with a source override
    dd_core_config_t* config = dd_core_config_create("token", "service", "env");
    dd_core_config_set_application_storage_path(config, "app");
    dd_core_config_internal_set_source(config, "unity");
    auto test = CoreTestHarness::Init(config->config);
    dd_core_config_destroy(config);
    dd_core_t* core = CoreTestHarness::WrapForC(test);
    dd_logging_t* logging = dd_logging_init(core);
    dd_logger_t* logger = dd_logger_create(logging, nullptr);
    dd_core_start(core);

    // When we emit a log event and stop the core
    dd_logger_info(logger, "hello", nullptr, nullptr);
    dd_core_stop(core);

    // Then the HTTP request reflects the overridden source
    REQUIRE(test.client.requests.size() == 1);
    const auto& req = test.client.requests.front();
    REQUIRE(req.url.find("ddsource=unity") != std::string::npos);
    REQUIRE(req.headers.find("DD-EVP-ORIGIN: unity\r\n") != std::string::npos);

    dd_logger_destroy(logger);
    dd_logging_destroy(logging);
    dd_core_destroy(core);
  }

  SECTION("M use overridden sdk_version in request headers W sdk_version set") {
    // Given a core configured with an sdk_version override
    dd_core_config_t* config = dd_core_config_create("token", "service", "env");
    dd_core_config_set_application_storage_path(config, "app");
    dd_core_config_internal_set_sdk_version(config, "99.0.0");
    auto test = CoreTestHarness::Init(config->config);
    dd_core_config_destroy(config);
    dd_core_t* core = CoreTestHarness::WrapForC(test);
    dd_logging_t* logging = dd_logging_init(core);
    dd_logger_t* logger = dd_logger_create(logging, nullptr);
    dd_core_start(core);

    // When we emit a log event and stop the core
    dd_logger_info(logger, "hello", nullptr, nullptr);
    dd_core_stop(core);

    // Then the HTTP request reflects the overridden SDK version
    REQUIRE(test.client.requests.size() == 1);
    const auto& req = test.client.requests.front();
    REQUIRE(req.headers.find("DD-EVP-ORIGIN-VERSION: 99.0.0\r\n") != std::string::npos);

    dd_logger_destroy(logger);
    dd_logging_destroy(logging);
    dd_core_destroy(core);
  }
}

TEST_CASE("dd_core_config_internal_set_ca_certificates", "[unit][core][c-api]") {
  // Given a config that stores data in the directory that CoreTestHarness prepares
  dd_core_config_t* config = dd_core_config_create("token", "service", "env");
  dd_core_config_set_application_storage_path(config, "app");

  SECTION("M safely do nothing W config is null") {
    const char data[] = "pem-data";
    dd_core_config_internal_set_ca_certificates(nullptr, data, sizeof(data) - 1);
  }

  SECTION("M pass no CA certificates to HTTP client W option not set") {
    // When we create a core from a config without CA certificates
    auto test = CoreTestHarness::Init(config->config);

    // Then the HTTP client is created with no CA certificate data
    REQUIRE(test.client.ca_certificates.empty());
  }

  SECTION(
      "M pass a copy of the data to HTTP client W caller's buffer changed after set"
  ) {
    // Given CA certificates set from a buffer which isn't null-terminated, and whose
    // length is given only by the size argument, which is then overwritten
    std::vector<char> buffer = {'p', 'e', 'm', '-', 'd', 'a', 't', 'a'};
    dd_core_config_internal_set_ca_certificates(config, buffer.data(), 3);
    std::fill(buffer.begin(), buffer.end(), 'x');

    // When we create a core from that config
    auto test = CoreTestHarness::Init(config->config);

    // Then the HTTP client is created with exactly `size` bytes of the original data
    REQUIRE(test.client.ca_certificates == "pem");
  }

  SECTION("M pass no CA certificates to HTTP client W option cleared") {
    // Given a config whose CA certificates were set, then cleared with either a null
    // pointer or a size of 0
    const char data[] = "pem-data";
    dd_core_config_internal_set_ca_certificates(config, data, sizeof(data) - 1);
    using Arguments = std::pair<const char*, size_t>;
    auto clear =
        GENERATE(Arguments{nullptr, sizeof(data) - 1}, Arguments{"pem-data", 0});
    dd_core_config_internal_set_ca_certificates(config, clear.first, clear.second);

    // When we create a core from that config
    auto test = CoreTestHarness::Init(config->config);

    // Then the HTTP client is created with no CA certificate data
    REQUIRE(test.client.ca_certificates.empty());
  }

  SECTION("M create a core W option set") {
    // Given a config with CA certificates, storing data in a temp directory
    TempDirectory tmpdir;
    dd_core_config_set_application_storage_path(config, tmpdir.path.c_str());
    const char data[] = "pem-data";
    dd_core_config_internal_set_ca_certificates(config, data, sizeof(data) - 1);

    // When we create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);

    // Then the core is valid
    REQUIRE(core != nullptr);
    dd_core_destroy(core);
  }

  dd_core_config_destroy(config);
}

TEST_CASE("dd_core_config null safety", "[unit][core][c-api]") {
  SECTION("M return null W a required argument is null") {
    REQUIRE(dd_core_config_create(nullptr, "service", "env") == nullptr);
    REQUIRE(dd_core_config_create("token", nullptr, "env") == nullptr);
    REQUIRE(dd_core_config_create("token", "service", nullptr) == nullptr);
  }

  SECTION("M safely do nothing W config is null") {
    dd_core_config_destroy(nullptr);
    dd_core_config_set_diagnostic_handler(nullptr, dd_stderr_diagnostic_handler);
    dd_core_config_set_diagnostic_handler_userdata(nullptr, nullptr);
    dd_core_config_set_diagnostic_threshold(nullptr, DD_DIAGNOSTIC_LEVEL_DEBUG);
    dd_core_config_set_application_storage_path(nullptr, ".");
    dd_core_config_set_site(nullptr, DD_SITE_EU1);
    dd_core_config_set_client_token(nullptr, "token");
    dd_core_config_set_service(nullptr, "service");
    dd_core_config_set_env(nullptr, "env");
    dd_core_config_set_version(nullptr, "1.0.0");
    dd_core_config_set_variant(nullptr, "variant");
    const dd_first_party_hosts_t hosts{nullptr, 0};
    dd_core_config_set_first_party_hosts(nullptr, &hosts);
    dd_core_config_set_first_party_hosts(nullptr, nullptr);
    dd_core_config_set_batch_size(nullptr, DD_BATCH_SIZE_SMALL);
    dd_core_config_set_upload_frequency(nullptr, DD_UPLOAD_FREQUENCY_FREQUENT);
    dd_core_config_set_batch_processing_level(nullptr, DD_BATCH_PROCESSING_LEVEL_LOW);
    dd_core_config_internal_flush_http_requests_on_stop(nullptr);
    dd_core_config_internal_set_custom_endpoint_url(nullptr, "http://localhost");
    dd_core_config_internal_set_source(nullptr, "source");
    dd_core_config_internal_set_sdk_version(nullptr, "1.0.0");
  }

  SECTION("M treat a null string as empty W setter is given null") {
    // Given a config whose service is then set to null
    DiagnosticMessageBuffer diagnostics;
    dd_core_config_t* config = dd_core_config_create("token", "service", "env");
    diagnostics.ConfigureC(config);
    dd_core_config_set_service(config, nullptr);

    // When we attempt to create a core from that config
    dd_core_t* core = dd_core_create(config, DD_TRACKING_CONSENT_PENDING);
    dd_core_config_destroy(config);

    // Then the config is rejected for having an empty service
    REQUIRE(core == nullptr);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(diagnostics.error[0].find("'service'") != std::string::npos);
  }
}
