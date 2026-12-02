#pragma once
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace her_memeries::domain {
struct DateRange {
    std::chrono::sys_days earliest, latest;
    std::string precision;
};
struct AgeRange {
    int minimum;
    int maximum;
};
struct BirthEstimate {
    std::optional<DateRange> range;
    bool conflict = false;
    std::vector<std::string> assumptions;
};
/**
 * 公历日期及年龄区间的确定性计算；缺少参照日期时不使用系统日期补齐。
 * 阶段只是显式的展示分组，不是人格因果或神经发育判断。
 * 开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
 */
std::optional<DateRange> parse_calendar(std::string_view text);
std::optional<DateRange> resolve_time(std::string_view text,
                                      const std::optional<DateRange> &reference);
DateRange birth_from_completed_age(int age, const DateRange &reference);
BirthEstimate intersect_birth_ranges(const std::vector<DateRange> &claims);
std::chrono::sys_days birthday_at(std::chrono::sys_days birth, int age);
AgeRange age_at(const DateRange &birth, const DateRange &event);
std::string life_stage(const AgeRange &age);
std::string format_date(std::chrono::sys_days date);
std::string range_label(const DateRange &range);
} // namespace her_memeries::domain
