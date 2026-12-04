// vtb/report_json.cpp - JSON report.
#include <format>
#include <vector>

#include "vtb/report.hpp"

namespace vtb {
namespace {

/// Minimal streaming JSON writer that tracks commas and indentation.
class JsonWriter {
public:
    explicit JsonWriter(std::ostream& out) : out_(out) {}

    JsonWriter& begin_object(std::string_view key = {}) { return open(key, '{'); }
    JsonWriter& end_object() { return close('}'); }
    JsonWriter& begin_array(std::string_view key = {}) { return open(key, '['); }
    JsonWriter& end_array() { return close(']'); }

    JsonWriter& field(std::string_view key, std::string_view value)
    {
        prefix(key);
        out_ << '"' << json_escape(value) << '"';
        return *this;
    }
    JsonWriter& field(std::string_view key, const char* value) { return field(key, std::string_view(value)); }
    JsonWriter& field(std::string_view key, const std::string& value) { return field(key, std::string_view(value)); }
    JsonWriter& field(std::string_view key, double value)
    {
        prefix(key);
        out_ << std::format("{}", value);
        return *this;
    }
    JsonWriter& field(std::string_view key, std::uint64_t value)
    {
        prefix(key);
        out_ << value;
        return *this;
    }
    JsonWriter& field(std::string_view key, int value)
    {
        prefix(key);
        out_ << value;
        return *this;
    }
    JsonWriter& field(std::string_view key, bool value)
    {
        prefix(key);
        out_ << (value ? "true" : "false");
        return *this;
    }

    void finish() { out_ << '\n'; }

private:
    JsonWriter& open(std::string_view key, char bracket)
    {
        prefix(key);
        out_ << bracket;
        first_.push_back(true);
        return *this;
    }

    JsonWriter& close(char bracket)
    {
        const bool empty = first_.back();
        first_.pop_back();
        if (!empty) {
            newline();
        }
        out_ << bracket;
        return *this;
    }

    void prefix(std::string_view key)
    {
        if (!first_.empty()) {
            if (!first_.back()) {
                out_ << ',';
            }
            first_.back() = false;
            newline();
        }
        if (!key.empty()) {
            out_ << '"' << json_escape(key) << "\": ";
        }
    }

    void newline() { out_ << '\n' << std::string(first_.size() * 2, ' '); }

    std::ostream& out_;
    std::vector<bool> first_;  // per open container, true until something is written
};

}  // namespace

std::string json_escape(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
            } else {
                out += c;  // UTF-8 bytes pass through unchanged
            }
        }
    }
    return out;
}

void write_json(const RunReport& report, std::ostream& out)
{
    const RunSummary s = report.summary();
    JsonWriter w(out);
    w.begin_object();
    w.field("plan", report.plan_name);
    w.field("plan_file", report.plan_source);
    w.field("target", report.target);
    w.field("firmware_version", report.firmware_version);
    w.field("runner_version", report.runner_version);
    w.field("started_at", report.started_at);
    w.field("duration_ms", report.duration_ms);
    w.field("passed", report.all_passed());

    w.begin_object("summary");
    w.field("total", s.total).field("passed", s.passed).field("failed", s.failed);
    w.field("errors", s.errors).field("skipped", s.skipped);
    w.end_object();

    const LinkCounters& c = report.link;
    w.begin_object("link");
    w.field("requests", c.requests).field("retries", c.retries).field("timeouts", c.timeouts);
    w.field("stale_responses", c.stale_responses).field("rx_frames", c.rx_frames);
    w.field("rx_crc_errors", c.rx_crc_errors).field("rx_length_errors", c.rx_length_errors);
    w.field("rx_partial_dropped", c.rx_partial_dropped).field("telemetry_dropped", c.telemetry_dropped);
    w.end_object();

    w.begin_array("tests");
    for (const TestRecord& t : report.tests) {
        w.begin_object();
        w.field("name", t.name).field("line", t.line).field("verdict", verdict_name(t.verdict));
        w.field("duration_ms", t.duration_ms);
        if (!t.error.empty()) {
            w.field("error", t.error);
        }
        w.begin_array("checks");
        for (const CheckRecord& ch : t.checks) {
            w.begin_object();
            w.field("line", ch.line).field("check", ch.description).field("measured", ch.measured);
            w.field("limit", ch.limit).field("passed", ch.passed);
            w.end_object();
        }
        w.end_array();
        w.begin_array("log");
        for (const LogRecord& l : t.log) {
            w.begin_object();
            w.field("t_ms", l.t_ms).field("line", l.line).field("text", l.text);
            w.end_object();
        }
        w.end_array();
        w.end_object();
    }
    w.end_array();
    w.end_object();
    w.finish();
}

}  // namespace vtb
