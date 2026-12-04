// vtb-runner - runs a test plan against the sensor node and writes reports.
//
//   vtb-runner --port 5555 --html report.html plans/smoke.vtp
#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "vtb/device_client.hpp"
#include "vtb/errors.hpp"
#include "vtb/plan.hpp"
#include "vtb/report.hpp"
#include "vtb/runner.hpp"

namespace {

constexpr int kExitPassed = 0;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
constexpr int kExitNoDevice = 3;

constexpr std::string_view kUsage = R"(usage: vtb-runner [options] <plan.vtp>

Runs a test plan against the sensor node firmware over its TCP link
(QEMU's UART1) and writes the results as JSON, HTML and JUnit XML reports.

options:
  --host <address>        device address (default 127.0.0.1)
  --port <n>              device TCP port (default 5555)
  --connect-timeout <ms>  keep trying to connect this long (default 10000)
  --filter <text>         run only the tests whose name contains <text>
  --stop-on-failure       skip the remaining tests after the first that fails
  --json <file>           write a JSON report
  --html <file>           write an HTML report
  --junit <file>          write a JUnit XML report (for CI)
  --trace                 print every frame sent and received (to stderr)
  --check                 only check the plan for mistakes; don't connect
  --list                  list the tests in the plan; don't connect
  --help, --version

exit codes: 0 all tests passed, 1 a test did not pass,
            2 usage or plan error, 3 device not reachable
)";

class UsageError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Options {
    std::string host = "127.0.0.1";
    std::uint16_t port = 5555;
    std::chrono::milliseconds connect_timeout{10000};
    std::string filter;
    bool stop_on_failure = false;
    std::string json_path;
    std::string html_path;
    std::string junit_path;
    bool trace = false;
    bool check_only = false;
    bool list_only = false;
    bool help = false;
    bool version = false;
    std::string plan_path;
};

long long parse_integer(std::string_view text, std::string_view option, long long min, long long max)
{
    long long value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() || value < min || value > max) {
        throw UsageError(std::format("{} needs a whole number from {} to {}, got '{}'", option, min, max, text));
    }
    return value;
}

Options parse_args(int argc, char** argv)
{
    Options o;
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const auto value = [&]() -> std::string_view {
            if (i + 1 >= args.size()) {
                throw UsageError(std::format("{} needs a value", arg));
            }
            return args[++i];
        };

        if (arg == "--host") {
            o.host = value();
        } else if (arg == "--port") {
            o.port = static_cast<std::uint16_t>(parse_integer(value(), arg, 1, 65535));
        } else if (arg == "--connect-timeout") {
            o.connect_timeout = std::chrono::milliseconds{parse_integer(value(), arg, 0, 600000)};
        } else if (arg == "--filter") {
            o.filter = value();
        } else if (arg == "--stop-on-failure") {
            o.stop_on_failure = true;
        } else if (arg == "--json") {
            o.json_path = value();
        } else if (arg == "--html") {
            o.html_path = value();
        } else if (arg == "--junit") {
            o.junit_path = value();
        } else if (arg == "--trace") {
            o.trace = true;
        } else if (arg == "--check") {
            o.check_only = true;
        } else if (arg == "--list") {
            o.list_only = true;
        } else if (arg == "--help" || arg == "-h") {
            o.help = true;
        } else if (arg == "--version") {
            o.version = true;
        } else if (arg.starts_with('-')) {
            throw UsageError(std::format("unknown option '{}'", arg));
        } else if (o.plan_path.empty()) {
            o.plan_path = arg;
        } else {
            throw UsageError("give only one plan file");
        }
    }
    if (!o.help && !o.version && o.plan_path.empty()) {
        throw UsageError("no plan file given");
    }
    return o;
}

using ReportWriter = void (*)(const vtb::RunReport&, std::ostream&);

void save_report(const std::string& path, ReportWriter writer, const vtb::RunReport& report)
{
    if (path.empty()) {
        return;
    }
    const std::filesystem::path file_path(path);
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path());
    }
    std::ofstream file(file_path, std::ios::binary);
    if (!file) {
        throw std::runtime_error(std::format("cannot write {}", path));
    }
    writer(report, file);
    std::cout << "report: " << path << '\n';
}

void print_summary(const vtb::RunReport& report)
{
    const vtb::RunSummary s = report.summary();
    std::cout << std::format("[==========] {} test(s) ran in {:.2f} s\n", s.total, report.duration_ms / 1000.0);
    std::cout << std::format("[  PASSED  ] {} test(s)\n", s.passed);
    for (const vtb::TestRecord& t : report.tests) {
        if (t.verdict != vtb::Verdict::Pass) {
            std::cout << std::format("[ {:^8} ] {}\n", vtb::verdict_name(t.verdict), t.name);
        }
    }
    const vtb::LinkCounters& c = report.link;
    std::cout << std::format("link: {} requests, {} retries, {} timeouts, {} stale responses, {} frames received\n",
                             c.requests, c.retries, c.timeouts, c.stale_responses, c.rx_frames);
}

}  // namespace

int main(int argc, char** argv)
{
    Options opt;
    try {
        opt = parse_args(argc, argv);
    } catch (const UsageError& e) {
        std::cerr << "vtb-runner: " << e.what() << "\n\n" << kUsage;
        return kExitUsage;
    }
    if (opt.help) {
        std::cout << kUsage;
        return kExitPassed;
    }
    if (opt.version) {
        std::cout << "vtb-runner " << VTB_HOST_VERSION << '\n';
        return kExitPassed;
    }

    vtb::plan::Plan plan;
    try {
        plan = vtb::plan::load(opt.plan_path);
    } catch (const vtb::plan::PlanError& e) {
        std::cerr << e.what() << '\n';
        return kExitUsage;
    }

    if (opt.check_only) {
        std::size_t steps = 0;
        for (const auto& t : plan.tests) {
            steps += t.steps.size();
        }
        std::cout << std::format("{}: OK, plan \"{}\": {} tests, {} steps\n", opt.plan_path, plan.name,
                                 plan.tests.size(), steps);
        return kExitPassed;
    }
    if (opt.list_only) {
        std::cout << std::format("plan \"{}\"\n", plan.name);
        for (const auto& t : plan.tests) {
            std::cout << std::format("  line {:<4} {} ({} steps)\n", t.line, t.name, t.steps.size());
        }
        return kExitPassed;
    }

    const auto matches = [&](const vtb::plan::TestCase& t) { return t.name.find(opt.filter) != std::string::npos; };
    if (std::ranges::none_of(plan.tests, matches)) {
        std::cerr << std::format("vtb-runner: no test name contains \"{}\"\n", opt.filter);
        return kExitUsage;
    }

    try {
        vtb::DeviceClient device(opt.host, opt.port, opt.connect_timeout);
        if (opt.trace) {
            device.set_trace(&std::cerr);
        }
        vtb::RunOptions run;
        run.filter = opt.filter;
        run.stop_on_failure = opt.stop_on_failure;
        run.console = &std::cout;
        run.target = std::format("{}:{}", opt.host, opt.port);

        const vtb::RunReport report = vtb::run_plan(plan, device, run);
        print_summary(report);
        save_report(opt.json_path, vtb::write_json, report);
        save_report(opt.html_path, vtb::write_html, report);
        save_report(opt.junit_path, vtb::write_junit, report);
        return report.all_passed() ? kExitPassed : kExitFailed;
    } catch (const vtb::DeviceError& e) {
        std::cerr << "vtb-runner: device not reachable: " << e.what() << '\n';
        return kExitNoDevice;
    } catch (const std::exception& e) {
        std::cerr << "vtb-runner: " << e.what() << '\n';
        return kExitFailed;
    }
}
