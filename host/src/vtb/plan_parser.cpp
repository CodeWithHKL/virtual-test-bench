// vtb/plan_parser.cpp - Parser for *.vtp test plans.
//
// One command per line. '#' starts a comment and "double quotes" group words
// into one argument. Unknown names and `expect` lines on measurements no
// earlier step produces are rejected up front, so typos show up before a
// long run, not halfway through it.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <numeric>
#include <set>
#include <span>
#include <sstream>

#include "vtb/messages.hpp"
#include "vtb/plan.hpp"
#include "vtb/protocol.h"

namespace vtb::plan {
namespace {

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

// ---- Measurement names ------------------------------------------------------------
constexpr std::string_view kInfoFields[] = {"protocol_version", "firmware",   "sensor_count",
                                            "reset_reason",     "boot_count", "uptime_ms"};
constexpr std::string_view kStatsFields[] = {
    "rx_frames",      "rx_crc_errors",     "rx_len_errors",   "rx_timeouts",
    "rx_overflows",   "tx_frames",         "nacks",           "sensor_samples",
    "stack_free_sensor", "stack_free_comm", "stack_free_supervisor"};
constexpr std::string_view kReadingFields[] = {"status", "value", "samples"};
constexpr std::string_view kTelemetryFields[] = {"count", "min_gap_ms", "max_gap_ms", "not_ok"};
constexpr std::string_view kRebootFields[] = {"time_ms", "missed_polls"};
constexpr std::string_view kReplyFields[] = {"kind", "nack", "length"};

void add_fields(std::vector<std::string>& out, std::string_view prefix, std::span<const std::string_view> fields)
{
    for (const std::string_view field : fields) {
        out.push_back(std::format("{}.{}", prefix, field));
    }
}

constexpr std::string_view kCommands[] = {"ping",        "info",        "read",           "stats",  "fault",
                                          "hang",        "crash",       "stream",         "telemetry", "wait",
                                          "wait_status", "wait_reboot", "wait_disconnect", "reset", "send",
                                          "inject",      "expect",      "save",           "set",    "test"};

// ---- Small text helpers --------------------------------------------------------------
bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

std::string_view trim(std::string_view s)
{
    while (!s.empty() && is_space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

bool is_identifier(std::string_view s)
{
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) {
        return false;
    }
    return std::ranges::all_of(s, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

/// Decimal ("25", "-1.5", "1e3") or hexadecimal ("0x55") number.
std::optional<double> parse_number(std::string_view text)
{
    bool negative = false;
    if (!text.empty() && (text.front() == '-' || text.front() == '+')) {
        negative = text.front() == '-';
        text.remove_prefix(1);
    }
    if (text.empty()) {
        return std::nullopt;
    }
    const char* end = text.data() + text.size();
    double value = 0.0;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        std::uint64_t hex = 0;
        const auto [ptr, ec] = std::from_chars(text.data() + 2, end, hex, 16);
        if (ec != std::errc{} || ptr != end) {
            return std::nullopt;
        }
        value = static_cast<double>(hex);
    } else {
        const auto [ptr, ec] = std::from_chars(text.data(), end, value);
        if (ec != std::errc{} || ptr != end || !std::isfinite(value)) {
            return std::nullopt;
        }
    }
    return negative ? -value : value;
}

std::size_t edit_distance(std::string_view a, std::string_view b)
{
    std::vector<std::size_t> prev(b.size() + 1);
    std::vector<std::size_t> cur(b.size() + 1);
    std::iota(prev.begin(), prev.end(), std::size_t{0});
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t substitute = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, substitute});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

/// " (did you mean 'x'?)" for the closest candidate, if it is close enough.
template <typename Range>
std::string did_you_mean(std::string_view word, const Range& candidates)
{
    std::string_view best;
    std::size_t best_distance = std::max<std::size_t>(2, word.size() / 3) + 1;
    for (const auto& candidate : candidates) {
        const std::size_t d = edit_distance(word, candidate);
        if (d < best_distance) {
            best_distance = d;
            best = candidate;
        }
    }
    return best.empty() ? std::string{} : std::format(" (did you mean '{}'?)", best);
}

/// Which step to add so that `measurement` exists, for error messages.
std::string producer_hint(std::string_view measurement)
{
    const std::string_view prefix = measurement.substr(0, measurement.find('.'));
    if (measurement.ends_with(".detect_ms")) {
        return std::format("wait_status {} <STATUS> within <time>", prefix);
    }
    if (parse_sensor(prefix)) {
        return std::format("read {}", prefix);
    }
    if (prefix == "telemetry") return "telemetry <duration>";
    if (prefix == "reboot") return "wait_reboot within <time>";
    if (prefix == "disconnect") return "wait_disconnect within <time>";
    if (prefix == "reply") return "send <type>";
    if (prefix == "inject") return "inject <fault>";
    return std::string(prefix);  // info, stats, ping
}

// ---- Tokenizer -------------------------------------------------------------------------
struct Token {
    std::string text;
    bool quoted = false;
};

struct TokenizedLine {
    std::vector<Token> tokens;
    std::string_view code;  // the line without its comment, trimmed
};

// ---- Parser ------------------------------------------------------------------------------
class Parser {
public:
    explicit Parser(std::string source) : source_(std::move(source)) {}

    Plan run(std::string_view text)
    {
        plan_.source = source_;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t end = text.find('\n', start);
            std::string_view line = text.substr(start, end == std::string_view::npos ? std::string_view::npos
                                                                                     : end - start);
            if (line.ends_with('\r')) {
                line.remove_suffix(1);
            }
            ++line_;
            handle_line(line);
            if (end == std::string_view::npos) {
                break;
            }
            start = end + 1;
        }
        finish();
        return std::move(plan_);
    }

private:
    [[noreturn]] void fail(const std::string& message) const { throw PlanError(source_, line_, message); }

    TokenizedLine tokenize(std::string_view line) const
    {
        TokenizedLine out;
        std::size_t i = 0;
        std::size_t code_end = line.size();
        while (i < line.size()) {
            const char c = line[i];
            if (is_space(c)) {
                ++i;
            } else if (c == '#') {
                code_end = i;
                break;
            } else if (c == '"') {
                std::string text;
                bool closed = false;
                ++i;
                while (i < line.size()) {
                    const char ch = line[i++];
                    if (ch == '\\' && i < line.size()) {
                        const char escaped = line[i++];
                        text += escaped == 'n' ? '\n' : escaped;
                    } else if (ch == '"') {
                        closed = true;
                        break;
                    } else {
                        text += ch;
                    }
                }
                if (!closed) {
                    fail("missing closing quote");
                }
                out.tokens.push_back({std::move(text), true});
            } else {
                const std::size_t begin = i;
                while (i < line.size() && !is_space(line[i]) && line[i] != '#' && line[i] != '"') {
                    ++i;
                }
                out.tokens.push_back({std::string(line.substr(begin, i - begin)), false});
            }
        }
        out.code = trim(line.substr(0, code_end));
        return out;
    }

    // ---- Token cursor --------------------------------------------------------------
    bool at_end() const { return pos_ >= tokens_.size(); }

    const Token& next(std::string_view what)
    {
        if (at_end()) {
            fail(std::format("missing {}", what));
        }
        return tokens_[pos_++];
    }

    std::string_view peek() const { return at_end() ? std::string_view{} : std::string_view(tokens_[pos_].text); }

    std::string word(std::string_view what)
    {
        const Token& t = next(what);
        if (t.quoted) {
            fail(std::format("expected {}, not a quoted string", what));
        }
        return t.text;
    }

    void keyword(std::string_view kw)
    {
        const Token& t = next(std::format("'{}'", kw));
        if (t.quoted || t.text != kw) {
            fail(std::format("expected '{}', got '{}'", kw, t.text));
        }
    }

    void expect_end() const
    {
        if (!at_end()) {
            fail(std::format("unexpected '{}' at the end of the line", tokens_[pos_].text));
        }
    }

    std::string quoted(std::string_view what)
    {
        const Token& t = next(what);
        if (!t.quoted) {
            fail(std::format("{} must be in double quotes", what));
        }
        return t.text;
    }

    double number(std::string_view what)
    {
        const Token& t = next(what);
        const auto value = t.quoted ? std::nullopt : parse_number(t.text);
        if (!value) {
            fail(std::format("expected {}, got '{}'", what, t.text));
        }
        return *value;
    }

    /// "500", "500ms", "500 ms", "2s", "1.5 s"
    Millis duration(std::string_view what)
    {
        const Token& t = next(what);
        std::string_view text = t.text;
        double scale = 1.0;
        bool has_unit = true;
        if (text.ends_with("ms")) {
            text.remove_suffix(2);
        } else if (text.ends_with('s')) {
            text.remove_suffix(1);
            scale = 1000.0;
        } else {
            has_unit = false;
        }
        const auto value = t.quoted ? std::nullopt : parse_number(text);
        if (!value || *value < 0) {
            fail(std::format("expected {} such as 500ms or 2s, got '{}'", what, t.text));
        }
        if (!has_unit && (peek() == "ms" || peek() == "s")) {
            scale = peek() == "s" ? 1000.0 : 1.0;
            ++pos_;
        }
        const double ms = *value * scale;
        if (ms > 3'600'000.0) {
            fail("durations are limited to 1 hour");
        }
        return Millis{static_cast<Millis::rep>(std::llround(ms))};
    }

    std::uint8_t sensor()
    {
        const std::string name = word("a sensor name (temperature, humidity, supply)");
        const auto id = parse_sensor(name);
        if (!id) {
            std::vector<std::string_view> names;
            for (const SensorSpec& s : kSensors) {
                names.push_back(s.name);
            }
            fail(std::format("unknown sensor '{}'{}", name, did_you_mean(name, names)));
        }
        return *id;
    }

    std::uint8_t byte_value(const Token& t)
    {
        const auto value = t.quoted ? std::nullopt : parse_number(t.text);
        if (!value || *value < 0 || *value > 255 || std::trunc(*value) != *value) {
            fail(std::format("expected a byte (0-255 or 0x00-0xFF), got '{}'", t.text));
        }
        return static_cast<std::uint8_t>(*value);
    }

    Operand operand()
    {
        const Token& t = next("a value to compare with");
        Operand op;
        if (t.quoted) {
            op.kind = Operand::Kind::Symbol;
            op.name = t.text;
            return op;
        }
        if (const auto value = parse_number(t.text)) {
            op.kind = Operand::Kind::Number;
            op.number = *value;
            return op;
        }
        const bool has_offset = peek() == "+" || peek() == "-";
        if (variables_.contains(t.text)) {
            op.kind = Operand::Kind::Variable;
            op.name = t.text;
            if (has_offset) {
                const double sign = tokens_[pos_++].text == "-" ? -1.0 : 1.0;
                op.number = sign * number("a number after + or -");
            }
            return op;
        }
        if (has_offset) {
            fail(std::format("'{}' is not a saved variable: add 'save <measurement> as {}' first", t.text, t.text));
        }
        op.kind = Operand::Kind::Symbol;
        op.name = t.text;
        return op;
    }

    void check_measurement(const std::string& name) const
    {
        if (available_.contains(name)) {
            return;
        }
        const auto& all = all_measurements();
        if (std::ranges::find(all, name) != all.end()) {
            fail(std::format("'{}' is not measured yet in this test: add a '{}' step before this line", name,
                             producer_hint(name)));
        }
        fail(std::format("unknown measurement '{}'{}", name, did_you_mean(name, all)));
    }

    // ---- Lines --------------------------------------------------------------------------
    void handle_line(std::string_view line)
    {
        TokenizedLine tl = tokenize(line);
        tokens_ = std::move(tl.tokens);
        pos_ = 0;
        if (tokens_.empty()) {
            return;
        }
        if (tokens_[0].quoted) {
            fail("a line must start with a command, not a quoted string");
        }
        const std::string command = tokens_[pos_++].text;

        if (command == "plan") {
            if (!plan_.name.empty()) {
                fail("only one 'plan' line is allowed");
            }
            plan_.name = quoted("the plan name");
            expect_end();
            return;
        }
        if (plan_.name.empty()) {
            fail("a plan must start with: plan \"<name>\"");
        }
        if (command == "set") {
            parse_setting();
            return;
        }
        if (command == "test") {
            start_test();
            return;
        }
        if (plan_.tests.empty()) {
            fail(std::format("'{}' must be inside a test: add a line test \"<name>\" first", command));
        }
        Step step{line_, std::string(tl.code), parse_step(command)};
        for (std::string& name : produced_measurements(step.action)) {
            available_.insert(std::move(name));
        }
        plan_.tests.back().steps.push_back(std::move(step));
    }

    void parse_setting()
    {
        if (!plan_.tests.empty()) {
            fail("'set' lines must come before the first test");
        }
        const std::string name = word("a setting name (response_timeout, retries)");
        if (name == "response_timeout") {
            plan_.settings.response_timeout = duration("a timeout");
            if (plan_.settings.response_timeout.count() == 0) {
                fail("response_timeout must be more than 0");
            }
        } else if (name == "retries") {
            const double n = number("a number of retries");
            if (n < 0 || n > 10 || std::trunc(n) != n) {
                fail("retries must be a whole number from 0 to 10");
            }
            plan_.settings.retries = static_cast<int>(n);
        } else {
            fail(std::format("unknown setting '{}' (known: response_timeout, retries)", name));
        }
        expect_end();
    }

    void start_test()
    {
        if (!plan_.tests.empty() && plan_.tests.back().steps.empty()) {
            fail(std::format("test \"{}\" has no steps", plan_.tests.back().name));
        }
        TestCase test;
        test.name = quoted("the test name");
        test.line = line_;
        expect_end();
        if (std::ranges::find(plan_.tests, test.name, &TestCase::name) != plan_.tests.end()) {
            fail(std::format("there is already a test named \"{}\"", test.name));
        }
        plan_.tests.push_back(std::move(test));
        // Each test starts with no measurements or variables.
        available_.clear();
        variables_.clear();
    }

    Action parse_step(const std::string& command)
    {
        if (command == "ping") {
            Ping p{"hello"};
            if (!at_end()) {
                p.payload = next("the ping payload").text;
            }
            if (p.payload.size() > 64) {
                fail("a ping payload can be at most 64 bytes");
            }
            expect_end();
            return p;
        }
        if (command == "info") {
            expect_end();
            return Info{};
        }
        if (command == "read") {
            ReadSensor r{sensor()};
            expect_end();
            return r;
        }
        if (command == "stats") {
            expect_end();
            return Stats{};
        }
        if (command == "fault") {
            return parse_fault();
        }
        if (command == "hang") {
            expect_end();
            return Hang{};
        }
        if (command == "crash") {
            expect_end();
            return Crash{};
        }
        if (command == "reset") {
            expect_end();
            return Reset{};
        }
        if (command == "stream") {
            Stream s;
            if (peek() == "off") {
                ++pos_;
            } else {
                s.period = duration("a period, or 'off'");
                if (s.period < Millis{VTB_STREAM_MIN_PERIOD_MS} || s.period > Millis{VTB_STREAM_MAX_PERIOD_MS}) {
                    fail(std::format("the stream period must be {} to {} ms", VTB_STREAM_MIN_PERIOD_MS,
                                     VTB_STREAM_MAX_PERIOD_MS));
                }
            }
            expect_end();
            return s;
        }
        if (command == "telemetry") {
            CollectTelemetry t{duration("how long to collect telemetry")};
            expect_end();
            return t;
        }
        if (command == "wait") {
            Wait w{duration("how long to wait")};
            expect_end();
            return w;
        }
        if (command == "wait_status") {
            WaitStatus w;
            w.sensor = sensor();
            const std::string status = word("a status (OK, NOT_READY, OFFLINE, OUT_OF_RANGE, SPIKE, STUCK)");
            const auto value = parse_status(status);
            if (!value) {
                fail(std::format("unknown status '{}' (known: OK, NOT_READY, OFFLINE, OUT_OF_RANGE, SPIKE, STUCK)",
                                 status));
            }
            w.status = *value;
            keyword("within");
            w.within = duration("a time limit");
            expect_end();
            return w;
        }
        if (command == "wait_reboot") {
            if (!available_.contains("info.boot_count")) {
                fail("'wait_reboot' needs an 'info' step earlier in the same test, to know the boot count "
                     "before the reboot");
            }
            keyword("within");
            WaitReboot w{duration("a time limit")};
            expect_end();
            return w;
        }
        if (command == "wait_disconnect") {
            keyword("within");
            WaitDisconnect w{duration("a time limit")};
            expect_end();
            return w;
        }
        if (command == "send") {
            return parse_send();
        }
        if (command == "inject") {
            const std::string what = word("a link fault (crc_error, truncated_frame, length_error)");
            Inject i;
            if (what == "crc_error") {
                i.fault = LinkFault::CrcError;
            } else if (what == "truncated_frame") {
                i.fault = LinkFault::TruncatedFrame;
            } else if (what == "length_error") {
                i.fault = LinkFault::LengthError;
            } else {
                fail(std::format("unknown link fault '{}' (known: crc_error, truncated_frame, length_error)", what));
            }
            expect_end();
            return i;
        }
        if (command == "expect") {
            return parse_expect();
        }
        if (command == "save") {
            Save s;
            s.measurement = word("a measurement name");
            check_measurement(s.measurement);
            keyword("as");
            s.variable = word("a variable name");
            if (!is_identifier(s.variable)) {
                fail(std::format("'{}' is not a valid variable name (letters, digits and _)", s.variable));
            }
            expect_end();
            variables_.insert(s.variable);
            return s;
        }
        fail(std::format("unknown command '{}'{}", command, did_you_mean(command, kCommands)));
    }

    Action parse_fault()
    {
        SetFault f;
        f.sensor = sensor();
        const std::string mode = word("a fault mode (none, stuck, noisy, offline, forced, drift)");
        const auto value = parse_fault_mode(mode);
        if (!value) {
            fail(std::format("unknown fault mode '{}' (known: none, stuck, noisy, offline, forced, drift)", mode));
        }
        f.mode = *value;
        if (f.mode == VTB_FAULT_NOISY || f.mode == VTB_FAULT_FORCED_VALUE || f.mode == VTB_FAULT_DRIFT) {
            const std::string_view unit = sensor_unit(f.sensor);
            const std::string what = f.mode == VTB_FAULT_NOISY  ? std::format("a noise amplitude in {}", unit)
                                     : f.mode == VTB_FAULT_DRIFT ? std::format("a drift rate in {} per second", unit)
                                                                 : std::format("the value to report, in {}", unit);
            f.param = number(what);
            if (std::abs(f.param * kMilliPerUnit) > 2.0e9) {
                fail("fault parameter is too large");
            }
        }
        expect_end();
        return f;
    }

    Action parse_send()
    {
        Send s;
        const Token& t = next("a message type (e.g. READ_SENSOR or 0x55)");
        if (const auto type = parse_message_type(t.text)) {
            s.type = *type;
        } else {
            s.type = byte_value(t);
        }
        while (!at_end()) {
            const Token& b = tokens_[pos_++];
            if (b.quoted) {
                s.payload.insert(s.payload.end(), b.text.begin(), b.text.end());
            } else {
                s.payload.push_back(byte_value(b));
            }
        }
        if (s.payload.size() > VTB_MAX_PAYLOAD) {
            fail(std::format("payload is {} bytes, the maximum is {}", s.payload.size(), VTB_MAX_PAYLOAD));
        }
        return s;
    }

    Action parse_expect()
    {
        Expect e;
        e.measurement = word("a measurement name (e.g. temperature.value)");
        check_measurement(e.measurement);
        const std::string op = word("a comparison (==, !=, <, <=, >, >=, between)");
        if (op == "between") {
            e.op = Op::Between;
            e.value = operand();
            keyword("and");
            e.upper = operand();
            for (const Operand* o : {&e.value, &e.upper}) {
                if (o->kind == Operand::Kind::Symbol) {
                    fail(std::format("'between' needs numbers or saved variables, not '{}'", o->name));
                }
            }
            if (e.value.kind == Operand::Kind::Number && e.upper.kind == Operand::Kind::Number &&
                e.value.number > e.upper.number) {
                fail("the lower limit is above the upper limit");
            }
        } else {
            static constexpr std::pair<std::string_view, Op> kOps[] = {
                {"==", Op::Eq}, {"!=", Op::Ne}, {"<", Op::Lt}, {"<=", Op::Le}, {">", Op::Gt}, {">=", Op::Ge}};
            const auto it = std::ranges::find(kOps, op, &std::pair<std::string_view, Op>::first);
            if (it == std::end(kOps)) {
                fail(std::format("unknown comparison '{}' (use ==, !=, <, <=, >, >= or between)", op));
            }
            e.op = it->second;
            e.value = operand();
        }
        expect_end();
        return e;
    }

    void finish()
    {
        if (plan_.name.empty()) {
            throw PlanError(source_, 1, "empty plan: it must start with plan \"<name>\"");
        }
        if (plan_.tests.empty()) {
            throw PlanError(source_, line_, "the plan has no tests");
        }
        if (plan_.tests.back().steps.empty()) {
            throw PlanError(source_, plan_.tests.back().line,
                            std::format("test \"{}\" has no steps", plan_.tests.back().name));
        }
    }

    std::string source_;
    int line_ = 0;
    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
    Plan plan_;
    std::set<std::string, std::less<>> available_;  // measurements produced so far in this test
    std::set<std::string, std::less<>> variables_;  // variables saved so far in this test
};

}  // namespace

PlanError::PlanError(const std::string& source, int line, const std::string& message)
    : std::runtime_error(std::format("{}:{}: {}", source, line, message)), line_(line)
{
}

Plan parse(std::string_view text, const std::string& source_name) { return Parser(source_name).run(text); }

Plan load(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw PlanError(path.string(), 0, "cannot open the file");
    }
    std::ostringstream content;
    content << file.rdbuf();
    return parse(content.str(), path.filename().string());
}

std::vector<std::string> produced_measurements(const Action& action)
{
    std::vector<std::string> out;
    std::visit(Overloaded{
                   [&](const Ping&) { out.emplace_back("ping.rtt_ms"); },
                   [&](const Info&) { add_fields(out, "info", kInfoFields); },
                   [&](const ReadSensor& r) { add_fields(out, sensor_name(r.sensor), kReadingFields); },
                   [&](const Stats&) { add_fields(out, "stats", kStatsFields); },
                   [&](const CollectTelemetry&) { add_fields(out, "telemetry", kTelemetryFields); },
                   [&](const WaitStatus& w) {
                       add_fields(out, sensor_name(w.sensor), kReadingFields);
                       out.push_back(sensor_name(w.sensor) + ".detect_ms");
                   },
                   [&](const WaitReboot&) {
                       add_fields(out, "info", kInfoFields);
                       add_fields(out, "reboot", kRebootFields);
                   },
                   [&](const WaitDisconnect&) { out.emplace_back("disconnect.time_ms"); },
                   [&](const Send&) { add_fields(out, "reply", kReplyFields); },
                   [&](const Inject&) { out.emplace_back("inject.replies"); },
                   [](const auto&) {},  // actions that measure nothing
               },
               action);
    return out;
}

const std::vector<std::string>& all_measurements()
{
    static const std::vector<std::string> all = [] {
        std::vector<std::string> names{"ping.rtt_ms", "disconnect.time_ms", "inject.replies"};
        add_fields(names, "info", kInfoFields);
        add_fields(names, "stats", kStatsFields);
        add_fields(names, "telemetry", kTelemetryFields);
        add_fields(names, "reboot", kRebootFields);
        add_fields(names, "reply", kReplyFields);
        for (const SensorSpec& s : kSensors) {
            add_fields(names, s.name, kReadingFields);
            names.push_back(std::format("{}.detect_ms", s.name));
        }
        return names;
    }();
    return all;
}

std::string_view op_symbol(Op op)
{
    switch (op) {
    case Op::Eq: return "==";
    case Op::Ne: return "!=";
    case Op::Lt: return "<";
    case Op::Le: return "<=";
    case Op::Gt: return ">";
    case Op::Ge: return ">=";
    case Op::Between: return "between";
    }
    return "?";
}

std::string_view link_fault_name(LinkFault fault)
{
    switch (fault) {
    case LinkFault::CrcError: return "crc_error";
    case LinkFault::TruncatedFrame: return "truncated_frame";
    case LinkFault::LengthError: return "length_error";
    }
    return "?";
}

}  // namespace vtb::plan
