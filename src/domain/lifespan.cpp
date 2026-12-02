#include "domain/lifespan.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <iomanip>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace her_memeries::domain {
namespace {
using namespace std::chrono;
std::optional<sys_days> day(int y, unsigned m, unsigned d) {
    if (y < 1 || y > 9999)
        return std::nullopt;
    const year_month_day date{year(y), month(m), std::chrono::day(d)};
    if (!date.ok())
        return std::nullopt;
    return sys_days{date};
}
sys_days shift_years(sys_days source, int delta) {
    auto date = year_month_day(source);
    const auto y = year(int(date.year()) + delta);
    if (int(y) < 1 || int(y) > 9999)
        throw std::invalid_argument("calendar_range_unsupported");
    auto shifted = year_month_day{y, date.month(), date.day()};
    if (!shifted.ok())
        shifted = year_month_day{y / date.month() / last};
    return sys_days{shifted};
}
int completed_years(sys_days birth, sys_days current) {
    const auto b = year_month_day{birth}, e = year_month_day{current};
    int years = int(e.year()) - int(b.year());
    if (e.month() < b.month() || (e.month() == b.month() && e.day() < b.day()))
        --years;
    return years;
}
int integer(const std::string &s) {
    int value = 0;
    auto [p, e] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (e != std::errc{} || p != s.data() + s.size())
        return -1;
    return value;
}
int chinese_number(const std::string &s) {
    if (auto v = integer(s); v >= 0)
        return v;
    const std::vector<std::pair<std::string, int>> digits{
        {"零", 0}, {"一", 1}, {"二", 2}, {"两", 2}, {"三", 3}, {"四", 4},
        {"五", 5}, {"六", 6}, {"七", 7}, {"八", 8}, {"九", 9}};
    int total = 0, current = 0;
    std::size_t at = 0;
    while (at < s.size()) {
        bool found = false;
        for (const auto &[symbol, value] : digits)
            if (s.compare(at, symbol.size(), symbol) == 0) {
                current = value;
                at += symbol.size();
                found = true;
                break;
            }
        if (found)
            continue;
        if (s.compare(at, 3, "十") == 0) {
            total += (current == 0 ? 1 : current) * 10;
            current = 0;
            at += 3;
            continue;
        }
        if (s.compare(at, 3, "百") == 0) {
            total += (current == 0 ? 1 : current) * 100;
            current = 0;
            at += 3;
            continue;
        }
        return -1;
    }
    return total + current;
}
} // namespace
std::optional<DateRange> parse_calendar(std::string_view input) {
    std::string text{input};
    std::erase_if(text, [](unsigned char c) { return c < 128 && std::isspace(c); });
    std::smatch match;
    static const std::regex exact(R"(^([0-9]{4})(?:-|年)([0-9]{1,2})(?:-|月)([0-9]{1,2})(?:日)?$)");
    static const std::regex monthly(R"(^([0-9]{4})(?:-|年)([0-9]{1,2})(?:月)?$)");
    static const std::regex yearly(R"(^([0-9]{4})(?:年)?$)");
    if (std::regex_match(text, match, exact)) {
        auto d = day(integer(match[1]), static_cast<unsigned>(integer(match[2])),
                     static_cast<unsigned>(integer(match[3])));
        if (!d)
            return std::nullopt;
        return DateRange{*d, *d, "day"};
    }
    if (std::regex_match(text, match, monthly)) {
        int y = integer(match[1]), m = integer(match[2]);
        auto first = day(y, static_cast<unsigned>(m), 1);
        if (!first)
            return std::nullopt;
        const auto last =
            std::chrono::sys_days{std::chrono::year(y) /
                                  std::chrono::month(static_cast<unsigned>(m)) / std::chrono::last};
        return DateRange{*first, last, "month"};
    }
    if (std::regex_match(text, match, yearly)) {
        int y = integer(match[1]);
        auto first = day(y, 1, 1), last = day(y, 12, 31);
        if (!first || !last)
            return std::nullopt;
        return DateRange{*first, *last, "year"};
    }
    return std::nullopt;
}
std::optional<DateRange> resolve_time(std::string_view input,
                                      const std::optional<DateRange> &reference) {
    if (auto direct = parse_calendar(input))
        return direct;
    if (!reference)
        return std::nullopt;
    using namespace std::chrono;
    const std::vector<std::pair<std::string, int>> days_map{
        {"今天", 0}, {"昨天", -1}, {"前天", -2}, {"明天", 1}, {"后天", 2}};
    for (const auto &[text, delta] : days_map)
        if (input == text)
            return DateRange{reference->earliest + days(delta), reference->latest + days(delta),
                             reference->precision};
    const std::string text{input};
    auto suffix = text.find("年前");
    if (suffix != std::string::npos && suffix + 6 == text.size()) {
        const int count = chinese_number(text.substr(0, suffix));
        if (count < 0 || count > 9998)
            return std::nullopt;
        const auto first_year = int(year_month_day(reference->earliest).year()) - count,
                   last_year = int(year_month_day(reference->latest).year()) - count;
        auto first = day(first_year, 1, 1), last = day(last_year, 12, 31);
        if (!first || !last)
            return std::nullopt;
        return DateRange{*first, *last, "year"};
    }
    return std::nullopt;
}
DateRange birth_from_completed_age(int age, const DateRange &reference) {
    using namespace std::chrono;
    if (age < 0 || age > 9998)
        throw std::invalid_argument("age_out_of_calendar_range");
    auto earliest = shift_years(reference.earliest, -age - 1) + days(1),
         latest = shift_years(reference.latest, -age);
    return {earliest, latest, "range"};
}
BirthEstimate intersect_birth_ranges(const std::vector<DateRange> &claims) {
    if (claims.empty())
        return {};
    auto earliest = claims.front().earliest, latest = claims.front().latest;
    for (const auto &claim : claims) {
        earliest = std::max(earliest, claim.earliest);
        latest = std::min(latest, claim.latest);
    }
    if (earliest > latest)
        return {std::nullopt, true, {}};
    return {DateRange{earliest, latest, earliest == latest ? "day" : "range"}, false, {}};
}
AgeRange age_at(const DateRange &birth, const DateRange &event) {
    return {completed_years(birth.latest, event.earliest),
            completed_years(birth.earliest, event.latest)};
}
std::chrono::sys_days birthday_at(std::chrono::sys_days birth, int age) {
    const auto shifted = shift_years(birth, age);
    using namespace std::chrono;
    const year_month_day original{birth}, result{shifted};
    return original.month() == February && original.day() == std::chrono::day(29) &&
                   !result.year().is_leap()
               ? shifted + days(1)
               : shifted;
}
std::string life_stage(const AgeRange &age) {
    if (age.minimum < 0)
        return "unknown";
    auto stage = [](int value) {
        return value < 12 ? "childhood" : value < 18 ? "adolescence" : "adulthood";
    };
    return std::string(stage(age.minimum)) == stage(age.maximum) ? stage(age.minimum) : "mixed";
}
std::string format_date(std::chrono::sys_days value) {
    const std::chrono::year_month_day d{value};
    std::ostringstream out;
    out << std::setfill('0') << std::setw(4) << int(d.year()) << '-' << std::setw(2)
        << unsigned(d.month()) << '-' << std::setw(2) << unsigned(d.day());
    return out.str();
}
std::string range_label(const DateRange &range) {
    const auto start = format_date(range.earliest), end = format_date(range.latest);
    if (start == end)
        return start;
    if (range.precision == "year" && start.substr(0, 4) == end.substr(0, 4))
        return start.substr(0, 4);
    if (range.precision == "month" && start.substr(0, 7) == end.substr(0, 7))
        return start.substr(0, 7);
    return start + " — " + end;
}
} // namespace her_memeries::domain
