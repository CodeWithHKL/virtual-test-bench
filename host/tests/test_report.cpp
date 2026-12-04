// Unit tests for the report writers.
#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>

#include "vtb/report.hpp"

namespace vtb {
namespace {

RunReport sample_report()
{
    RunReport r;
    r.plan_name = "Smoke <test> & \"more\"";
    r.plan_source = "smoke.vtp";
    r.target = "127.0.0.1:5555";
    r.firmware_version = "0.2.0";
    r.runner_version = "0.3.0";
    r.started_at = "2026-12-05T10:00:00Z";
    r.duration_ms = 1234.5;

    TestRecord pass;
    pass.name = "passes";
    pass.verdict = Verdict::Pass;
    pass.checks.push_back({5, "expect supply.value between 3.2 and 3.4", "3.3 V", "3.2 .. 3.4 V", true});
    pass.log.push_back({1.5, 4, "supply = 3.3 V [OK], sample #1"});

    TestRecord fail;
    fail.name = "fails";
    fail.verdict = Verdict::Fail;
    fail.checks.push_back({9, "expect temperature.value < 0", "25 °C", "< 0 °C", false});

    TestRecord error;
    error.name = "errors";
    error.verdict = Verdict::Error;
    error.error = "line 12: no response to GET_INFO";

    r.tests = {pass, fail, error};
    return r;
}

TEST(JsonEscape, EscapesQuotesBackslashesAndControlCharacters)
{
    EXPECT_EQ(json_escape("a\"b\\c\nd\x01"), "a\\\"b\\\\c\\nd\\u0001");
    EXPECT_EQ(json_escape("25 °C"), "25 °C") << "UTF-8 passes through";
}

TEST(XmlEscape, EscapesMarkup) { EXPECT_EQ(xml_escape("<a href=\"x\">&'"), "&lt;a href=&quot;x&quot;&gt;&amp;&#39;"); }

TEST(Summary, CountsEachVerdict)
{
    const RunSummary s = sample_report().summary();
    EXPECT_EQ(s.total, 3);
    EXPECT_EQ(s.passed, 1);
    EXPECT_EQ(s.failed, 1);
    EXPECT_EQ(s.errors, 1);
    EXPECT_FALSE(sample_report().all_passed());
}

TEST(JsonReport, ContainsSummaryChecksAndEscapedText)
{
    std::ostringstream out;
    write_json(sample_report(), out);
    const std::string json = out.str();
    EXPECT_NE(json.find("\"plan\": \"Smoke <test> & \\\"more\\\"\""), std::string::npos) << json;
    EXPECT_NE(json.find("\"passed\": false"), std::string::npos);
    EXPECT_NE(json.find("\"failed\": 1"), std::string::npos);
    EXPECT_NE(json.find("\"verdict\": \"ERROR\""), std::string::npos);
    EXPECT_NE(json.find("\"limit\": \"3.2 .. 3.4 V\""), std::string::npos);
    // Cheap check that every bracket is closed.
    EXPECT_EQ(std::ranges::count(json, '{'), std::ranges::count(json, '}'));
    EXPECT_EQ(std::ranges::count(json, '['), std::ranges::count(json, ']'));
}

TEST(HtmlReport, EscapesTextAndOpensTheTestsThatNeedAttention)
{
    std::ostringstream out;
    write_html(sample_report(), out);
    const std::string html = out.str();
    EXPECT_EQ(html.find("<test>"), std::string::npos) << "plan name must be escaped";
    EXPECT_NE(html.find("Smoke &lt;test&gt; &amp; &quot;more&quot;"), std::string::npos);
    EXPECT_NE(html.find("2 of 3 tests did not pass"), std::string::npos);
    EXPECT_NE(html.find("<details open>"), std::string::npos);
    EXPECT_NE(html.find("line 12: no response to GET_INFO"), std::string::npos);
}

TEST(JunitReport, HasFailureAndErrorElements)
{
    std::ostringstream out;
    write_junit(sample_report(), out);
    const std::string xml = out.str();
    EXPECT_NE(xml.find("tests=\"3\" failures=\"1\" errors=\"1\""), std::string::npos) << xml;
    EXPECT_NE(xml.find("<testcase classname=\"smoke.vtp\" name=\"passes\" time=\"0.000\"/>"), std::string::npos);
    EXPECT_NE(xml.find("<failure message=\"line 9: expect temperature.value &lt; 0\">measured 25 °C, limit &lt; 0 °C"),
              std::string::npos);
    EXPECT_NE(xml.find("<error message=\"line 12: no response to GET_INFO\"/>"), std::string::npos);
}

}  // namespace
}  // namespace vtb
