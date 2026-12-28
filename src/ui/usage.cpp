#include <app_resources.h>
#include <huxerui/charts.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "ui/design.h"
#include "ui/workspace.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

namespace {
View DailyUsage(const UsageReport& report, int count, bool tokens, const ColorScheme& colors) {
  double peak = 0.0;
  std::vector<ChartCategory> categories;
  std::vector<CategoryDatum> first, second;
  for (auto day = report.today - count + 1; day <= report.today; ++day) {
    const auto date = std::chrono::year_month_day{std::chrono::sys_days{std::chrono::days{day}}};
    const auto key = std::to_string(day);
    categories.push_back({key, std::to_string(static_cast<unsigned>(date.month())) + "/" +
                               std::to_string(static_cast<unsigned>(date.day()))});
    const auto it = report.days.find(day);
    const auto usage = it == report.days.end() ? UsageTotals{} : it->second;
    const auto& totals = usage.tokens;
    first.push_back({key, key, static_cast<double>(tokens ? totals.input_tokens : totals.model_turns)});
    second.push_back({key, key, static_cast<double>(tokens ? totals.output_tokens : totals.tool_calls)});
    peak = std::max(peak, first.back().value + second.back().value);
  }
  // All counts are nonnegative integers, even for an empty reporting period.
  const double step = std::max(1.0, std::ceil(peak / 4.0));
  std::vector<ChartTick> ticks;
  for (int i = 0; i <= 4; ++i) ticks.push_back({step * i, std::to_string(std::llround(step * i))});
  const auto primary = Brush(colors.primary);
  const auto secondary = Brush(colors.on_tertiary_container);
  return BarChart(CategoryChartData(std::move(categories), {
      CategorySeries(tokens ? "input" : "model", tokens ? app::strings::usage_input : app::strings::usage_turns,
                     std::move(first)),
      CategorySeries(tokens ? "output" : "tool", tokens ? app::strings::usage_output : app::strings::usage_tools,
                     std::move(second)),
  })).Mode(BarMode::Stacked)
      .ValueAxis(ChartAxis::Linear().Domain({0.0, step * 4}).Ticks(std::move(ticks)))
      .CategoryAxis(ChartAxis::Category().TickCount(7))
      .SeriesStyle(tokens ? "input" : "model", {.fill = primary, .stroke = primary})
      .SeriesStyle(tokens ? "output" : "tool", {.fill = secondary, .stroke = secondary})
      .Legend({.interactive = false}).Tooltip({.shared = true}).Animation({.enabled = true})
      .With(Frame{.height = 228.0F}).Key("usage-trend");
}

View ModelShare(const UsageReport& report, const AgentAppState& state, bool compact, const ColorScheme& colors) {
  std::vector<PieDatum> slices;
  for (const auto& [model, totals] : report.models) {
    slices.push_back({model.id.value + "/" + std::to_string(model.version), state.Describe(model),
                      static_cast<double>(totals.runs)});
  }
  std::stable_sort(slices.begin(), slices.end(), [](const auto& a, const auto& b) { return a.value > b.value; });
  // Keep the legend readable. The full breakdown below includes every model.
  if (slices.size() > 5) {
    slices[4].key = "other";
    slices[4].label = app::strings::usage_other;
    for (std::size_t i = 5; i < slices.size(); ++i) slices[4].value += slices[i].value;
    slices.resize(5);
  }
  const auto height = compact ? 186.0F + 26.0F * slices.size() : 206.0F;
  // Distinct model IDs can hash to the same default palette entry.
  const Color palette[]{colors.primary, colors.on_tertiary_container, colors.secondary, colors.error, colors.on_surface};
  auto chart = PieChart(PieChartData(slices));
  for (std::size_t i = 0; i < slices.size(); ++i) {
    chart = std::move(chart).SliceStyle(slices[i].key, {.fill = Brush(palette[i])});
  }
  return std::move(chart)
      .Style({.inner_radius = 0.68F, .rounded_caps = true})
      .Legend({.interactive = false, .placement = compact ? ChartLegendPlacement::Bottom : ChartLegendPlacement::End})
      .Tooltip({.enabled = true}).With(Frame{.height = height}).Key("usage-share");
}
} // namespace

[[huxerui::composable]]
View UsageSettings() {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto report = UseState(std::shared_ptr<UsageReport>{});
  auto revision = UseState(0);
  auto period = UseState(7);
  auto measure = UseState(std::optional<bool>{});
  Lifecycle([=] {
    report = std::shared_ptr<UsageReport>{};
    auto job = tasks.Launch([=]() -> Task<void> {
      auto result = co_await state->ReadUsage();
      report = std::make_shared<UsageReport>(std::move(result));
    });
    return [job] { job.Cancel(); };
  }, revision.Get());
  const auto data = report.Get();
  if (!data) return ProgressCircle().With(Frame{.width = 22.0F, .height = 22.0F});
  const auto& colors = UseTheme().colors;
  const auto muted = colors.on_surface_variant;
  const bool tokens = measure.Get().value_or(data->total.tokens.input_tokens || data->total.tokens.output_tokens);
  auto metrics = [muted](const UsageTotals& totals, std::optional<std::size_t> sessions = {}) {
    auto stat = [muted](StringResource label, std::uint64_t value) {
      return Column {
        Text(label, TextRole::Label).With(Foreground(muted)),
        Text(std::to_string(value), TextRole::Title),
      }.With(Spacing(3.0F), Grow());
    };
    return Column {
      Row {
        stat(app::strings::usage_runs, totals.runs),
        stat(app::strings::usage_input, totals.tokens.input_tokens),
        stat(app::strings::usage_output, totals.tokens.output_tokens),
      }.With(Spacing(8.0F)),
      Row {
        sessions ? stat(app::strings::usage_sessions, *sessions) : Spacer().With(Grow()),
        stat(app::strings::usage_turns, totals.tokens.model_turns),
        stat(app::strings::usage_tools, totals.tokens.tool_calls),
      }.With(Spacing(8.0F)),
    }.With(Spacing(12.0F), CrossAlign(CrossAxisAlignment::Stretch));
  };
  std::vector<View> items{
    Row {
      SectionTitle(app::strings::usage_summary).With(Grow()),
      ActionIcon(app::images::ic_refresh, app::strings::files_refresh, [revision] { ++revision; },
                 false, true, "usage-refresh", 30.0F),
    }.With(CrossAlign(CrossAxisAlignment::Center)),
    Text(app::strings::usage_explain, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant)),
    data->incomplete ? StatusBanner(BannerTone::Warning, app::strings::usage_partial) : View{},
    metrics(data->total, data->sessions),
    Divider(),
    SectionTitle(app::strings::usage_trend),
    Flow {
      SegmentBar({
        {app::strings::usage_week, period.Get() == 7, [period] { period = 7; }, "usage-week"},
        {app::strings::usage_month, period.Get() == 30, [period] { period = 30; }, "usage-month"},
      }),
      SegmentBar({
        {app::strings::usage_calls, !tokens, [measure] { measure = false; }, "usage-calls"},
        {app::strings::usage_tokens, tokens, [measure] { measure = true; }, "usage-tokens"},
      }),
    }.With(Spacing(8.0F)),
    DailyUsage(*data, period.Get(), tokens, colors),
  };
  if (!data->models.empty()) {
    items.push_back(Divider());
    items.push_back(SectionTitle(app::strings::usage_share));
    items.push_back(ModelShare(*data, *state, UseCompactWorkspace(), colors));
    items.push_back(SectionTitle(app::strings::usage_models));
  }
  for (const auto& [model, totals] : data->models) {
    items.push_back(Divider());
    items.push_back(Text(state->Describe(model), TextRole::Title));
    items.push_back(metrics(totals));
  }
  return Column(std::move(items)).With(Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch)).Key("usage-report");
}

} // namespace ariamist
