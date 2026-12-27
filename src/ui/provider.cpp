#include <app_resources.h>
#include <algorithm>
#include <locale>
#include <sstream>
#include "ui/design.h"
#include "ui/provider.h"

#if ARIAMIST_USE_MODULES
import ariamist.agent;
#else
#include "agent/runtime.h"
#endif

namespace ariamist {
using namespace huxerui;

std::vector<std::string> SplitModels(std::string_view value) {
  std::vector<std::string> names;
  while (!value.empty()) {
    const auto end = value.find_first_of(",\n");
    auto name = value.substr(0, end);
    if (auto first = name.find_first_not_of(" \t\r"); first != name.npos) {
      name = name.substr(first, name.find_last_not_of(" \t\r") - first + 1);
      if (std::ranges::find(names, name) == names.end()) names.emplace_back(name);
    }
    if (end == value.npos) break;
    value.remove_prefix(end + 1);
  }
  return names;
}

[[huxerui::composable]]
View ProviderSecret(ProviderText token, std::string credential, std::string base, std::string key,
                    std::function<void()> submit) {
  auto host = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto visible = UseState(false);
  auto stored = UseState(TextEditingValue{});
  auto failed = UseState(false);
  auto loading = UseState(false);
  const bool show_saved = visible.Get() && token->text.empty() && !credential.empty();
  const auto toggle = [=] {
    if (visible.Get()) {
      visible = false;
      stored = TextEditingValue{};
    } else if (credential.empty() || !token->text.empty()) {
      visible = true;
    } else if (!loading.Get()) {
      loading = true;
      tasks.Launch([=]() -> Task<void> {
        auto result = co_await host->ProviderKeyAsync(credential, base);
        loading = false;
        failed = !result.Succeeded();
        if (result.Succeeded() && token->text.empty()) {
          stored = TextEditingValue::FromText(std::move(result).Value());
          visible = true;
        }
      });
    }
  };
  auto field = TextField(show_saved ? stored : token).Variant(TextFieldVariant::Outlined)
      .Label(app::strings::api_key).Secure(!visible.Get())
      .TrailingIcon(visible.Get() ? app::images::ic_eye_off : app::images::ic_eye,
                    visible.Get() ? app::strings::provider_hide : app::strings::provider_show)
      .OnTrailingIconClick(toggle)
      .OnChanged([=](const TextEditingValue& value) {
        failed = false;
        if (show_saved && value.text == stored->text) stored = value;
        else {
          stored = TextEditingValue{};
          token = value;
        }
      });
  if (!credential.empty()) field = std::move(field).Placeholder(app::strings::provider_key_saved);
  if (submit) field = std::move(field).OnSubmitted([tasks, submit] { tasks.Post(submit); });
  return Column {
    std::move(field).Key(std::move(key)),
    failed.Get() ? Text(app::strings::provider_key_needed, TextRole::Label)
        .With(Foreground(UseTheme().colors.error)) : View{},
  }.With(CrossAlign(CrossAxisAlignment::Stretch));
}

namespace {

[[huxerui::composable]]
View ChooseModels(DialogContext dialog, std::shared_ptr<const std::vector<std::string>> catalog,
                  ProviderModels names, State<EffortCatalog> efforts, std::shared_ptr<const EffortCatalog> fetched) {
  auto selected = UseState(names.Get());
  auto filter = UseState(TextEditingValue{});
  auto items = std::make_shared<std::vector<std::string>>();
  for (const auto& name : *catalog)
    if (name.contains(filter->text)) items->push_back(name);
  auto apply = [=] {
    auto updated = efforts.Get();
    if (updated.base != fetched->base) updated = {fetched->base, {}};
    for (const auto& id : *catalog) updated.models.erase(id);
    updated.models.insert(fetched->models.begin(), fetched->models.end());
    efforts = std::move(updated);
    names = selected.Get();
    dialog.Dismiss();
  };
  return DialogFrame(DialogSize::Wide, {
    DialogHeader(app::strings::provider_choose),
    TextField(filter).Placeholder(app::strings::provider_filter)
        .OnChanged([filter](const TextEditingValue& value) { filter = value; }).Key("model-filter"),
    items->empty() ? View(Text(app::strings::provider_empty, TextRole::Label)) :
      View(VirtualList(items->size(), [=](std::size_t i) {
        const auto name = items->at(i);
        return Checkbox(name, std::ranges::find(selected.Get(), name) != selected->end())
            .OnChanged([selected, name](bool on) {
              auto next = selected.Get();
              if (on) next.push_back(name);
              else std::erase(next, name);
              selected = std::move(next);
            }).With(Padding(6.0F)).Key("provider-pick/" + name);
      }).With(Frame{.height = std::min(300.0F, UseWindow().ClientSize().height * 0.4F)}, ScrollBar())),
  }, Row {
    Spacer(),
    SecondaryButton(app::strings::cancel, [dialog] { dialog.Dismiss(); }),
    Button(app::strings::provider_apply).OnClick(apply).With(Enabled{!selected->empty()}).Key("apply-models"),
  }.With(Spacing(8.0F), CrossAlign(CrossAxisAlignment::Center)));
}

enum class Lookup { Idle, Loading, Unauthorized, Unavailable, Empty, Invalid, NoKey };

[[huxerui::composable]]
View LookupMessage(Lookup status, const ProviderResponse& result) {
  if (status == Lookup::Idle) {
    std::vector<View> badges;
    if (!result.balance.empty()) badges.push_back(Badge(result.balance, BadgeTone::Success));
    auto quota = [&](StringResource label, std::optional<double> value) {
      if (!value) return;
      std::ostringstream percent;
      percent.imbue(std::locale::classic());
      percent.precision(4);
      percent << *value;
      badges.push_back(Badge(StringVariant::Format(label, std::move(percent).str()),
                             *value < 10 ? BadgeTone::Warning : BadgeTone::Success));
    };
    quota(app::strings::provider_quota_hours, result.five_hour_remaining);
    quota(app::strings::provider_quota_week, result.weekly_remaining);
    quota(app::strings::provider_quota_month, result.monthly_remaining);
    quota(app::strings::provider_quota_code, result.monthly_code_remaining);
    return badges.empty() ? View{} : Flow(std::move(badges)).With(Spacing(6.0F));
  }
  auto label = status == Lookup::Invalid ? app::strings::provider_invalid :
               status == Lookup::Unauthorized ? app::strings::provider_denied :
               status == Lookup::NoKey ? app::strings::provider_key_needed :
               status == Lookup::Empty ? app::strings::provider_empty :
               status == Lookup::Loading ? app::strings::provider_busy : app::strings::provider_unavailable;
  return Text(label, TextRole::Label).With(Foreground(UseTheme().colors.on_surface_variant));
}

Task<ProviderResponse> Request(std::shared_ptr<AgentAppState> state, ProviderQuery query, std::string credential,
                               std::string key, State<Lookup> status) {
  if (ProviderUrls(query).empty() || (query.balance && query.info.post && query.info.balance_url.empty())) {
    status = Lookup::Invalid;
    co_return ProviderResponse{};
  }
  status = Lookup::Loading;
  if (key.empty()) {
    auto result = co_await state->ProviderKeyAsync(credential, query.base_url);
    if (!result.Succeeded()) {
      status = Lookup::NoKey;
      co_return ProviderResponse{};
    }
    key = std::move(result).Value();
  }
  auto response = co_await UseService<ProviderClient>()->inspect(query, std::move(key));
  if (response.status == 401 || response.status == 403) status = Lookup::Unauthorized;
  else if (response.models.empty() && response.balance.empty() && !response.HasQuota()) status = query.balance ? Lookup::Unavailable : Lookup::Empty;
  else status = Lookup::Idle;
  co_return response;
}

} // namespace

[[huxerui::composable]]
View ProviderLookup(ProviderQuery query, std::string credential, ProviderText token, ProviderModels names,
                    State<EffortCatalog> efforts) {
  auto tasks = UseTaskScope();
  auto dialogs = UseDialog();
  auto host = UseService<AgentAppState>();
  auto status = UseState(Lookup::Idle);
  auto amount = UseState(ProviderResponse{});
  const bool enabled = status.Get() != Lookup::Loading && (!token->text.empty() || !credential.empty());
  auto request = [=](bool balance) {
    tasks.Launch([=]() mutable -> Task<void> {
      auto options = query;
      options.balance = balance;
      auto response = co_await Request(host, options, credential, token->text, status);
      if (balance) amount = std::move(response);
      else if (!response.models.empty()) {
        auto items = std::make_shared<const std::vector<std::string>>(std::move(response.models));
        auto fetched = std::make_shared<const EffortCatalog>(EffortCatalog{options.base_url, std::move(response.efforts)});
        dialogs.Show([=](DialogContext context) { return ChooseModels(context, items, names, efforts, fetched); });
      }
    });
  };
  return Column {
    Row {
      SecondaryButton(app::strings::provider_models, [request] { request(false); }, enabled, "fetch-models"),
      SecondaryButton(app::strings::provider_balance, [request] { request(true); }, enabled, "fetch-balance"),
    }.With(Spacing(6.0F)),
    LookupMessage(status.Get(), amount.Get()),
  }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch));
}

[[huxerui::composable]]
View BalanceButton(ProviderQuery query, std::string credential) {
  auto state = UseService<AgentAppState>();
  auto tasks = UseTaskScope();
  auto status = UseState(Lookup::Idle);
  auto amount = UseState(ProviderResponse{});
  return Column {
    SecondaryButton(app::strings::provider_balance, [=] {
      tasks.Launch([=]() -> Task<void> {
        auto response = co_await Request(state, query, credential, {}, status);
        amount = std::move(response);
      });
    }, status.Get() != Lookup::Loading, "provider-balance"),
    LookupMessage(status.Get(), amount.Get()),
  }.With(Spacing(4.0F));
}

} // namespace ariamist
