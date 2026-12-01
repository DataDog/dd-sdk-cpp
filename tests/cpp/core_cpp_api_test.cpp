// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "datadog/core.hpp"
#include "datadog/logging.hpp"
#include "datadog/rum.hpp"

#include "datadog/impl/core/platform/system_info.hpp"
#include "datadog/impl/types/diagnostics.hpp"

#include "support/catch.hpp"
#include "support/core.hpp"
#include "support/diagnostics.hpp"
#include "support/filesystem.hpp"
#include "support/json_validation.hpp"
#include "support/tempdir.hpp"

using namespace datadog;

TEST_CASE("Core null safety", "[unit][core][cpp-api]") {
  SECTION("M safely do nothing W this wraps nullptr") {
    // Given a CoreConfig that lacks required parameters
    CoreConfig config("", "", "");
    config.SetDiagnosticHandler(nullptr);

    // When we create a Core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then we get a valid object that handles all member functions calls as a no-op
    REQUIRE(core != nullptr);
    REQUIRE(core->CreateNetworkAdapter(TraceInjectionPolicy::All, 50.0F));
    REQUIRE(core->Start() == false);
    core->SetTrackingConsent(datadog::TrackingConsent::Granted);
    core->SetUserInfo("id", "name", "email");
    core->AddUserExtraInfo(Attribute::Object(0));
    core->ClearUserInfo();
    core->Stop();
    core->Internal_FlushWork();
  }
}

TEST_CASE("Core Internal_FlushWork", "[unit][core][cpp-api]") {
  const std::string granted_dir = "app/.datadog/main/12345/logs/v1";

  // Given a core with the logging feature registered, and a logger
  auto test = CoreTestHarness::Init(/*flush_http_requests=*/false);
  auto core = CoreTestHarness::WrapForCpp(test);
  auto logging = Logging::Register(core);
  auto logger = logging->CreateLogger();

  SECTION("M write a pending log event to disk W called on a started core") {
    // When we start the core, log a message, and flush work
    REQUIRE(core->Start());
    logger->Info("hello");
    core->Internal_FlushWork();

    // Then the log event is on disk while the core is still running, and nothing has
    // been uploaded
    REQUIRE(test.fs.Ls(granted_dir).size() == 1);
    REQUIRE(test.client.requests.empty());
    core->Stop();
  }

  SECTION("M return W called with no pending work") {
    // When we start the core and flush work twice without logging anything
    REQUIRE(core->Start());
    core->Internal_FlushWork();
    core->Internal_FlushWork();

    // Then both calls return, and no events have been written
    REQUIRE(test.fs.Ls(granted_dir).empty());
    core->Stop();
  }

  SECTION("M return W core is not started") {
    // When we flush work before starting the core, then it returns
    core->Internal_FlushWork();
  }

  SECTION("M return W core has been stopped") {
    // When we flush work after stopping the core, then it returns
    REQUIRE(core->Start());
    core->Stop();
    core->Internal_FlushWork();
  }
}

TEST_CASE("Core network adapter C++ API", "[unit][core][tracing][cpp-api]") {
  auto test = CoreTestHarness::Init();
  auto core = CoreTestHarness::WrapForCpp(test);
  auto adapter = core->CreateNetworkAdapter(TraceInjectionPolicy::All, 50.0F);
  REQUIRE(adapter);

  SECTION("M create distinct adapters W custom hosts supplied") {
    auto custom_adapter = core->CreateNetworkAdapter(
        TraceInjectionPolicy::Sampled,
        75.0F,
        FirstPartyHosts(
            std::vector<FirstPartyHost>{
                {"example.com", TracingHeaderTypes::Tracecontext}
            }
        )
    );
    REQUIRE(custom_adapter);
    REQUIRE(custom_adapter != adapter);
  }

  SECTION("M safely release an adapter W Core is already destroyed") {
    core.reset();
    REQUIRE(adapter);
    adapter.reset();
  }
}

TEST_CASE("CoreConfig SetFirstPartyHosts", "[unit][core][tracing][cpp-api]") {
  auto config = MOCK_CORE_CONFIG;
  const std::vector<FirstPartyHost> entries{
      {"example.com", TracingHeaderTypes::B3},
      {"example.org", TracingHeaderTypes::Default}
  };
  FirstPartyHosts fph(entries);

  // Make sure the FPHs are identical but internally all the data is independent copies
  auto check_copy = [](const FirstPartyHosts& input, const FirstPartyHosts& copy) {
    REQUIRE(&copy != &input);
    const auto& input_entries = CoreTestHarness::GetFirstPartyHostEntries(input);
    const auto& copied_entries = CoreTestHarness::GetFirstPartyHostEntries(copy);

    REQUIRE(copied_entries.size() == input_entries.size());

    // data() may or may be not be null if the array is empty, so it only makes sense to
    // compare if not empty
    if (copied_entries.size() != 0) {
      REQUIRE(copied_entries.data() != input_entries.data());
    }

    for (size_t i = 0; i < input_entries.size(); ++i) {
      REQUIRE(copied_entries[i].host == input_entries[i].host);
      REQUIRE(copied_entries[i].header_types == input_entries[i].header_types);
      REQUIRE(
          static_cast<const void*>(copied_entries[i].host.data()) !=
          static_cast<const void*>(input_entries[i].host.data())
      );
    }
  };

  SECTION("M leave hosts unset W setter is not called") {
    REQUIRE_FALSE(CoreTestHarness::GetFirstPartyHosts(config).has_value());
  }

  SECTION("M store hosts and header types W setter is called") {
    REQUIRE(&config.SetFirstPartyHosts(fph) == &config);
    const auto& confg_fph_optional = CoreTestHarness::GetFirstPartyHosts(config);
    REQUIRE(confg_fph_optional.has_value());
    check_copy(*confg_fph_optional, fph);
  }

  SECTION("M replace the entries W hosts are set multiple times") {
    const std::vector<FirstPartyHost> new_entries{
        {"test.com", TracingHeaderTypes::B3multi}
    };

    FirstPartyHosts new_fph(new_entries);

    config.SetFirstPartyHosts(fph);
    config.SetFirstPartyHosts(new_fph);

    const auto& confg_fph_optional = CoreTestHarness::GetFirstPartyHosts(config);
    REQUIRE(confg_fph_optional.has_value());
    check_copy(*confg_fph_optional, new_fph);
  }

  SECTION("M clear the entries W hosts are explicitly empty") {
    const FirstPartyHosts empty_hosts(std::vector<FirstPartyHost>{});
    config.SetFirstPartyHosts(fph);
    REQUIRE(&config.SetFirstPartyHosts(empty_hosts) == &config);

    const auto& config_fph_optional = CoreTestHarness::GetFirstPartyHosts(config);
    REQUIRE(config_fph_optional.has_value());
    check_copy(empty_hosts, *config_fph_optional);
  }
}

TEST_CASE("Core validation", "[unit][core][cpp-api][writes-to-cwd-datadog]") {
  // Capture diagnostic messages that would be printed to stderr by default
  DiagnosticMessageBuffer diagnostics;

  SECTION(
      "M accept config but print application-storage-path warning W initialized with "
      "required values"
  ) {
    // Given a config struct that's been initialized with the bare-minimum set of
    // values, without an explicit application storage path being configured
    CoreConfig config("my-client-token", "my-service", "my-env");
    diagnostics.ConfigureCpp(config);

    // When we attempt to create a core from that config
    {
      auto core = Core::Create(config, TrackingConsent::Pending);
    }

    // Then a single warning is emitted to let us know that the default behavior of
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
      "SetApplicationStoragePath called"
  ) {
    // Given a config struct that's been initialized with the bare-minimum set of
    // values, with an application storage path explicitly configured
    CoreConfig config("my-client-token", "my-service", "my-env");
    config.SetApplicationStoragePath(".");
    diagnostics.ConfigureCpp(config);

    // When we attempt to create a core from that config
    {
      auto core = Core::Create(config, TrackingConsent::Pending);
    }

    // Then no diagnostic warnings/errors are emitted
    REQUIRE(diagnostics.TotalSize() == 0);

    // And we find (and remove) a .datadog/main/<pid>/ directory
    PruneDotDatadogDir();
  }

  SECTION("M reject config W client_token is missing") {
    // Given a config struct that's missing a client_token value
    CoreConfig config("", "my-service", "my-env");
    diagnostics.ConfigureCpp(config);

    // When we attempt to create a core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'client_token' "
        "value in the core config"
    );
  }

  SECTION("M reject config W service is missing") {
    // Given a config struct that's missing a service value
    CoreConfig config("my-client-token", "", "my-env");
    diagnostics.ConfigureCpp(config);

    // When we attempt to create a core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'service' "
        "value in the core config"
    );
  }

  SECTION("M reject config W env is missing") {
    // Given a config struct that's missing an env value
    CoreConfig config("my-client-token", "my-service", "");
    diagnostics.ConfigureCpp(config);

    // When we attempt to create a core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then we receive a diagnostic error
    REQUIRE(diagnostics.TotalSize() == 1);
    REQUIRE(diagnostics.error.size() == 1);
    REQUIRE(
        diagnostics.error[0] ==
        "SDK initialization failed: application must supply a non-empty 'env' value in "
        "the core config"
    );
  }
}

TEST_CASE("Core application storage path", "[unit][core][cpp-api]") {
  // These tests use actual filesystem operations (in conjunction with TempDirectory)
  // to validate that the SDK writes events to the appropriate directory as configured.
  // We set up the SDK with logging, then produce a log event, then exit without
  // uploading any events; and then we assert that we got the expected set of filesystem
  // modifications and diagnostic output.
  struct TestParams {
    std::string_view name;
    std::function<TrackingConsent(CoreConfig&, TempDirectory&)> setup_func;
    std::function<void(bool, const DiagnosticMessageBuffer&, TempDirectory&)>
        assert_func;
  };
  std::vector<TestParams> tests = {
      {"M create new .datadog subdir and write events to it W storage path is tmpdir "
       "and no .datadog subdir exists {pending consent}",
       [](CoreConfig& config, TempDirectory& tmpdir) {
         // When we configure the SDK to use our temp directory for storage, without
         // explicitly setting tracking consent
         config.SetApplicationStoragePath(tmpdir.path);
         return TrackingConsent::Pending;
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
       [](CoreConfig& config, TempDirectory& tmpdir) {
         // When we configure the SDK to use our temp directory for storage, and we set
         // our initial tracking consent to 'granted'
         config.SetApplicationStoragePath(tmpdir.path);
         return TrackingConsent::Granted;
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
       [](CoreConfig& config, TempDirectory& tmpdir) {
         // When we create an existing .datadog/ subdirectory within tmpdir
         tmpdir.Mkdirs(".datadog");
         REQUIRE(tmpdir.DirectoryExists(".datadog"));

         // And we configure the SDK to use our temp directory for storage, and we set
         // our initial tracking consent to 'granted'
         config.SetApplicationStoragePath(tmpdir.path);
         return TrackingConsent::Granted;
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
       [](CoreConfig& config, TempDirectory& tmpdir) {
         // When we create an existing .datadog *file* within tmpdir, preventing a root
         // storage directory from being created on SDK start
         tmpdir.WriteFile(".datadog", "oh no, conflict");
         REQUIRE(tmpdir.FileExists(".datadog"));
         REQUIRE(!tmpdir.DirectoryExists(".datadog"));

         // And we configure the SDK to use our temp directory for storage
         config.SetApplicationStoragePath(tmpdir.path);
         return TrackingConsent::Pending;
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
         const std::string feature_path = ".datadog/main/" + GetPidString() + "/logs";
         REQUIRE(!tmpdir.DirectoryExists(feature_path));
         REQUIRE(tmpdir.FileExists(".datadog"));
       }},

      {"M fail with error on SDK start W storage path is nonexistent directory",
       [](CoreConfig& config, TempDirectory& tmpdir) {
         // When we configure the SDK to use a nonexistent directory for storage
         auto nonexistent_path = std::filesystem::path(tmpdir.path) / "nonexistent-dir";
         config.SetApplicationStoragePath(nonexistent_path.string());
         return TrackingConsent::Pending;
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
      CoreConfig config("my-client-token", "my-service", "my-env");
      DiagnosticMessageBuffer diagnostics;
      diagnostics.ConfigureCpp(config);

      // When we configure the application storage path used by this test case
      const auto tracking_consent = tt.setup_func(config, tmpdir);

      // And then we register logging, create a logger, and attempt to start the core
      auto core = Core::Create(config, tracking_consent);
      auto logging = Logging::Register(core);
      auto logger = logging->CreateLogger();
      const bool started = core->Start();

      // Next, assuming the core was started: When we emit a single log message and stop
      // the core, which should result in a single event being generated and flushed to
      // disk (log calls produce events synchronously, and stopping the core drains the
      // storage queue)
      if (started) {
        logger->Info("hello");
        core->Stop();
      }

      // Then our test case's assert function validates the expected results for:
      // - Whether the SDK started successfully
      // - What diagnostic errors were emitted, if any
      // - What changes were made to the filesystem (in our temp directory), if any
      tt.assert_func(started, diagnostics, tmpdir);
    }
  }
}

TEST_CASE(
    "CoreConfig Internal_SetSource / Internal_SetSdkVersion", "[unit][core][cpp-api]"
) {
  SECTION("M apply source override W Internal_SetSource called") {
    // Given a config with a source override
    CoreConfig config("token", "service", "env");
    config.SetApplicationStoragePath(".");
    config.Internal_SetSource("unity");

    // When we create a core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then the core is valid
    REQUIRE(core != nullptr);
  }

  SECTION("M overwrite existing value W Internal_SetSource called twice") {
    CoreConfig config("token", "service", "env");
    config.Internal_SetSource("unity");
    config.Internal_SetSource("flutter");

    // The second call should silently overwrite the first; creation should succeed
    config.SetApplicationStoragePath(".");
    auto core = Core::Create(config, TrackingConsent::Pending);
    REQUIRE(core != nullptr);
  }
}

TEST_CASE(
    "CoreConfig Internal_SetSource / Internal_SetSdkVersion in network requests",
    "[unit][core][cpp-api]"
) {
  SECTION("M use overridden source in request URL and headers W source set") {
    // Given a core configured with a source override
    CoreConfig config("token", "service", "env");
    config.SetApplicationStoragePath("app");
    config.Internal_SetSource("unity");
    auto test = CoreTestHarness::Init(config);
    auto core = CoreTestHarness::WrapForCpp(test);
    auto logging = Logging::Register(core);
    core->Start();

    // When we emit a log event and stop the core
    logging->CreateLogger()->Info("hello");
    core->Stop();

    // Then the HTTP request reflects the overridden source
    REQUIRE(test.client.requests.size() == 1);
    const auto& req = test.client.requests.front();
    REQUIRE(req.url.find("ddsource=unity") != std::string::npos);
    REQUIRE(req.headers.find("DD-EVP-ORIGIN: unity\r\n") != std::string::npos);
  }

  SECTION("M use overridden sdk_version in request headers W sdk_version set") {
    // Given a core configured with an sdk_version override
    CoreConfig config("token", "service", "env");
    config.SetApplicationStoragePath("app");
    config.Internal_SetSdkVersion("99.0.0");
    auto test = CoreTestHarness::Init(config);
    auto core = CoreTestHarness::WrapForCpp(test);
    auto logging = Logging::Register(core);
    core->Start();

    // When we emit a log event and stop the core
    logging->CreateLogger()->Info("hello");
    core->Stop();

    // Then the HTTP request reflects the overridden SDK version
    REQUIRE(test.client.requests.size() == 1);
    const auto& req = test.client.requests.front();
    REQUIRE(req.headers.find("DD-EVP-ORIGIN-VERSION: 99.0.0\r\n") != std::string::npos);
  }
}

TEST_CASE("CoreConfig Internal_SetCaCertificates", "[unit][core][cpp-api]") {
  // Given a config that stores data in the directory that CoreTestHarness prepares
  CoreConfig config("token", "service", "env");
  config.SetApplicationStoragePath("app");

  SECTION("M pass no CA certificates to HTTP client W option not set") {
    // When we create a core from a config without CA certificates
    auto test = CoreTestHarness::Init(config);

    // Then the HTTP client is created with no CA certificate data
    REQUIRE(test.client.ca_certificates.empty());
  }

  SECTION(
      "M pass a copy of the data to HTTP client W caller's buffer changed after set"
  ) {
    // Given CA certificates set from a buffer, which is then overwritten
    std::string buffer = "pem-data";
    config.Internal_SetCaCertificates(std::string_view{buffer}.substr(0, 3));
    buffer.assign(buffer.size(), 'x');

    // When we create a core from that config
    auto test = CoreTestHarness::Init(config);

    // Then the HTTP client is created with the original data
    REQUIRE(test.client.ca_certificates == "pem");
  }

  SECTION("M pass no CA certificates to HTTP client W option cleared") {
    // Given a config whose CA certificates were set, then cleared with an empty value
    config.Internal_SetCaCertificates("pem-data");
    config.Internal_SetCaCertificates("");

    // When we create a core from that config
    auto test = CoreTestHarness::Init(config);

    // Then the HTTP client is created with no CA certificate data
    REQUIRE(test.client.ca_certificates.empty());
  }

  SECTION("M create a core W option set") {
    // Given a config with CA certificates, storing data in a temp directory
    TempDirectory tmpdir;
    config.SetApplicationStoragePath(tmpdir.path);
    config.Internal_SetCaCertificates("pem-data");

    // When we create a core from that config
    auto core = Core::Create(config, TrackingConsent::Pending);

    // Then the core is valid
    REQUIRE(core != nullptr);
  }
}
