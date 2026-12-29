#include <app_resources.h>
#include "agent/questions.h"
#include "ui/design.h"
#include "ui/workspace.h"

namespace ariamist {
using namespace huxerui;
namespace {
namespace kit = huxerui::agentkit;
using Chat = std::shared_ptr<kit::Conversation>;

struct Page {
  std::vector<std::string> selected;
  TextEditingValue custom;
  bool operator==(const Page&) const = default;
};

struct Responses {
  kit::InteractionId id;
  std::vector<Page> pages;
  std::size_t index = 0;
  bool sending = false;
  bool failed = false;
  bool operator==(const Responses&) const = default;
};

bool HasText(const std::string& text) {
  return text.find_first_not_of(" \r\t\n") != std::string::npos;
}

[[huxerui::composable]]
View Questions(Chat chat, kit::InteractionId id, kit::Revision version, std::vector<AgentQuestion> questions) {
  auto tasks = UseTaskScope();
  auto state = UseState(Responses{});
  auto current = state->id == id ? state.Get() : Responses{id, std::vector<Page>(questions.size())};
  const auto index = current.index;
  const auto& page = current.pages[index];
  const auto& q = questions[index];
  const auto count = questions.size();
  const auto last = index + 1 == count;
  const auto multiple = q.multiple;
  const auto recommended = UseString(app::strings::ask_recommended);
  const auto colors = UseTheme().colors;
  const auto valid = (!page.selected.empty() || HasText(page.custom.text)) &&
                     !page.custom.composition && page.custom.text.size() <= 4096;
  const auto move = [=](bool skip) {
    if (state->id == id && state->sending) return;
    auto next = current;
    next.failed = false;
    if (skip) next.pages[index] = {};
    if (!last) {
      ++next.index;
      state = std::move(next);
      return;
    }
    next.sending = true;
    state = next;
    tasks.Launch([chat, state, id, version, next]() -> Task<void> {
      std::vector<AgentAnswer> answers;
      for (const auto& entry : next.pages) {
        auto text = HasText(entry.custom.text) ? entry.custom.text : std::string{};
        answers.push_back({entry.selected, text, entry.selected.empty() && text.empty()});
      }
      kit::InteractionReply reply{id, version, QuestionAnswers(answers)};
      auto result = co_await chat->SubmitAsync(kit::NewCommandId(), std::move(reply));
      if (!result.Succeeded() && state->id == id) {
        auto retry = state.Get();
        retry.sending = false;
        retry.failed = true;
        state = std::move(retry);
      }
    });
  };

  std::vector<View> fields;
  fields.push_back(Text(q.prompt, TextRole::Body).Key("ask-question"));
  for (std::size_t i = 0; i < q.options.size(); ++i) {
    const auto value = q.options[i];
    const bool on = std::ranges::find(page.selected, value) != page.selected.end();
    auto label = std::string(1, static_cast<char>('A' + i)) + ". " + value;
    if (value == q.recommended) label += "  ·  " + recommended;
    auto choose = [=](bool checked) {
      auto updated = current;
      auto& answer = updated.pages[index];
      if (!multiple) {
        answer.selected = {value};
        answer.custom = {};
      } else if (checked) answer.selected.push_back(value);
      else std::erase(answer.selected, value);
      state = std::move(updated);
    };
    auto key = "ask-option-" + std::to_string(i);
    if (multiple) fields.push_back(Checkbox(label, on).OnChanged(choose).Key(key));
    else fields.push_back(RadioButton(label, on).OnChanged(choose).Key(key));
  }
  auto placeholder = q.options.empty() ? app::strings::ask_text :
                     multiple ? app::strings::ask_extra : app::strings::ask_custom;
  fields.push_back(TextField(page.custom).Variant(TextFieldVariant::Outlined).Placeholder(placeholder)
      .LineLimits(TextFieldLineLimits::MultiLine(1, 3))
      .OnChanged([=](const TextEditingValue& value) {
        auto updated = current;
        auto& answer = updated.pages[index];
        answer.custom = value;
        if (!multiple && HasText(value.text)) answer.selected.clear();
        state = std::move(updated);
      }).Key("ask-custom"));
  return SectionCard({
    Row {
      Text(q.options.empty() ? app::strings::ask_text : multiple ? app::strings::ask_multiple : app::strings::ask_single,
           TextRole::Label).With(Foreground(colors.on_surface_variant)),
      Spacer(),
      Text(std::to_string(index + 1) + " / " + std::to_string(count), TextRole::Label)
          .With(Foreground(colors.on_surface_variant)).Key("ask-progress"),
    }.With(CrossAlign(CrossAxisAlignment::Center)),
    ScrollView(Column(std::move(fields)).With(Spacing(4.0F), CrossAlign(CrossAxisAlignment::Stretch)))
        .With(Frame{.max_height = 220.0F}, ScrollBar()).Key("ask-page-" + std::to_string(index)),
    current.failed || page.custom.text.size() > 4096
        ? Text(current.failed ? app::strings::ask_failed : app::strings::ask_long, TextRole::Label)
              .With(Foreground(colors.error)) : View{},
    Row {
      SecondaryButton(app::strings::ask_skip, [move] { move(true); }, !current.sending, "ask-skip"),
      Spacer(),
      index ? SecondaryButton(app::strings::ask_previous, [=] {
        auto back = current;
        --back.index;
        back.failed = false;
        state = std::move(back);
      }, !current.sending, "ask-previous") : View{},
      Button(last ? app::strings::ask_submit : app::strings::ask_next).OnClick([move] { move(false); })
          .With(Enabled{valid && !current.sending}).Key(last ? "ask-submit" : "ask-next"),
    }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Center)),
  }, 12.0F, 6.0F).With(Enabled{!current.sending}).Key("ask-card");
}
} // namespace

std::optional<View> AskUserCard(const kit::InteractionSnapshot& item, Chat chat) {
  auto form = std::get_if<kit::FormRequest>(&item.body);
  if (!form || item.state != kit::InteractionState::Pending) return {};
  auto questions = ReadQuestions(*form);
  if (questions.empty()) return {};
  return Questions(std::move(chat), item.id, item.version, std::move(questions));
}
} // namespace ariamist
