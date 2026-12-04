// vtb/report.hpp - Test reports in three formats.
//
//   JSON   every check, measurement and log line, for scripts
//   HTML   one self-contained page for people
//   JUnit  XML that CI systems display natively
#pragma once

#include <ostream>
#include <string>
#include <string_view>

#include "vtb/runner.hpp"

namespace vtb {

void write_json(const RunReport& report, std::ostream& out);
void write_html(const RunReport& report, std::ostream& out);
void write_junit(const RunReport& report, std::ostream& out);

[[nodiscard]] std::string json_escape(std::string_view text);
/// Escapes & < > " ' for HTML and XML.
[[nodiscard]] std::string xml_escape(std::string_view text);

}  // namespace vtb
