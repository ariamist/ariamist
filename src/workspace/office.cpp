#if ARIAMIST_DESKTOP
#include "workspace/office.h"
#include "workspace/arguments.h"
#include <algorithm>

namespace ariamist {
namespace kit = huxerui::agentkit;

huxerui::Task<std::optional<FileSnapshot>> WorkspaceAccess::OpenOffice(
    SessionId session, WorkspaceId id, Model model, std::string path) const {
  if (!backend_.office_snapshot || !Granted(session, id, model) || !ValidPath(path)) co_return std::nullopt;
  const auto revoked = grants_.at(session).revocation.get_token();
  auto file = co_await huxerui::RunWorker(backend_.office_snapshot, directories_.at(id), std::move(path), revoked);
  if (revoked.stop_requested() || !Granted(session, id, model)) co_return std::nullopt;
  co_return file;
}

kit::Async<std::string> WorkspaceAccess::SaveOffice(SessionId session, WorkspaceId id, Model model, Replacement patch) const {
  if (!backend_.office_write || !Granted(session, id, model) || !ValidPath(patch.path))
    co_return kit::AgentResult<std::string>::Failure({kit::ErrorCode::PermissionDenied, "Office access expired."});
  patch.revoked = grants_.at(session).revocation.get_token();
  co_return co_await huxerui::RunWorker(backend_.office_write, directories_.at(id), std::move(patch), std::stop_token{});
}

namespace workspace {
using namespace huxerui::office;
namespace {
DocumentFormat Format(std::string_view path) {
  if (FileFormat(path).kind != PreviewKind::Office) return DocumentFormat::Unknown;
  switch (path[path.size() - 4]) {
    case 'd': case 'D': return DocumentFormat::Docx;
    case 'x': case 'X': return DocumentFormat::Xlsx;
    default: return DocumentFormat::Pptx;
  }
}
} // namespace

std::optional<OfficeDocument> DecodeOffice(std::string_view path, std::string_view bytes) {
  try {
    auto type = Format(path);
    if (type == DocumentFormat::Unknown || bytes.size() > FileFormat(path).bytes) return {};
    ParseOptions options;
    options.extract_media_bytes = true;
    auto parsed = OfficeDocument::Open(std::as_bytes(std::span(bytes)), options);
    if (!parsed.Succeeded() || parsed->Format() != type) return {};
    return std::move(parsed).Value();
  } catch (const std::exception&) {
    return {};
  }
}

std::optional<std::string> EncodeOffice(const OfficeDocument& document) {
  try {
    auto bytes = document.SaveToBytes();
    if (!bytes.Succeeded() || bytes->empty() || bytes->size() > FileFormat("a.docx").bytes) return {};
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  } catch (const std::exception&) {
    return {};
  }
}

namespace {
// Page the extracted text, never raw package bytes. Keep byte offsets on UTF-8 boundaries.
struct Page {
  std::size_t skip;
  std::string text;
  static constexpr std::size_t limit = 48 * 1024;
  bool Add(std::string line) {
    line += '\n';
    auto start = std::min(skip, line.size());
    skip -= start;
    if (start < line.size()) text.append(line, start, limit + 1 - text.size());
    return text.size() > limit;
  }
};

void Extract(const OfficeDocument& doc, Page& page, std::stop_token stop) {
  if (auto word = doc.AsWord()) {
    int i = 0;
    for (const auto& block : word->blocks) {
      if (stop.stop_requested()) return;
      std::string label = "Block " + std::to_string(++i) + " ";
      if (block.kind == BlockKind::Paragraph) {
        if (page.Add(label + block.paragraph.PlainText())) return;
      } else if (block.kind == BlockKind::Table) {
        if (page.Add(label + "[table]")) return;
        for (const auto& row : block.table.rows) {
          std::string line;
          for (const auto& cell : row.cells) {
            if (!line.empty()) line += '\t';
            line += cell.PlainText();
          }
          if (page.Add(std::move(line))) return;
        }
      } else {
        if (page.Add(label + "[object] " + block.image_caption)) return;
        for (const auto& paragraph : block.textbox_paragraphs) if (page.Add(paragraph.PlainText())) return;
      }
    }
  } else if (auto book = doc.AsWorkbook()) {
    int i = 0;
    for (const auto& sheet : book->sheets) {
      if (page.Add("Sheet " + std::to_string(++i) + " " + sheet.name)) return;
      for (const auto& row : sheet.rows) {
        if (stop.stop_requested()) return;
        for (const auto& cell : row.cells) {
          auto text = cell.FormulaBarText();
          if (!cell.formula.empty()) text += " → " + std::string(cell.DisplayText());
          if (page.Add(cell.ref + " " + text)) return;
        }
      }
    }
  } else if (auto deck = doc.AsPresentation()) {
    int i = 0;
    for (const auto& slide : deck->slides) {
      if (stop.stop_requested() || page.Add("Slide " + std::to_string(++i) + " " + slide.title)) return;
      for (const auto& element : slide.elements) {
        auto text = element.PlainText();
        if (!text.empty() && text != slide.title && page.Add(std::move(text))) return;
      }
      if (!slide.notes.empty() && page.Add("Notes: " + slide.NotesText())) return;
    }
  }
}

using Object = Json::Object;

int Index(const Object& item, std::string_view key, int fallback = 0) {
  auto field = item.find(key);
  if (field == item.end()) return fallback;
  auto n = std::get_if<std::int64_t>(&field->second.value);
  return n && *n > 0 && *n <= 1048576 ? int(*n) : -1;
}

bool Apply(OfficeDocument& doc, const Json& change, bool first, std::string& preview) {
  auto item = std::get_if<Object>(&change.value);
  if (!item || item->empty()) return false;
  auto valid = [&](std::initializer_list<std::string_view> keys) {
    for (const auto& [key, value] : *item) {
      if (std::ranges::find(keys, key) == keys.end()) return false;
      const bool number = key == "block" || key == "heading" || key == "sheet" ||
                          key == "row" || key == "column" || key == "slide";
      if (number != std::holds_alternative<std::int64_t>(value.value)) return false;
      if (auto str = std::get_if<std::string>(&value.value)) {
        if (!Previewable(*str, true)) return false;
        preview += key + "=" + *str + " ";
      } else if (auto n = std::get_if<std::int64_t>(&value.value)) {
        preview += key + "=" + std::to_string(*n) + " ";
      } else return false;
    }
    preview += "\n";
    return preview.size() <= kTextLimit;
  };
  auto has = [&](const char* key) {
    return item->contains(key) && std::holds_alternative<std::string>(item->at(key).value);
  };
  if (doc.AsWord()) {
    if (!valid({"block", "text", "heading"}) || !has("text")) return false;
    auto text = Field(change, "text");
    auto block = Index(*item, "block"), heading = Index(*item, "heading");
    if (block < 0 || heading < 0 || heading > 6 || (block && heading)) return false;
    if (first) doc.AsWord()->blocks.clear();
    return block ? doc.SetParagraphText(block - 1, text) : doc.AppendParagraph(text, heading).has_value();
  }
  if (doc.AsWorkbook()) {
    if (has("add_sheet")) return valid({"add_sheet"}) && doc.AddWorksheet(Field(change, "add_sheet")).has_value();
    if (!valid({"sheet", "row", "column", "input"}) || !has("input")) return false;
    auto sheet = Index(*item, "sheet", 1), row = Index(*item, "row"), column = Index(*item, "column");
    return sheet > 0 && row > 0 && column > 0 && column <= 16384 &&
           doc.SetCellInput(sheet - 1, row, column, Field(change, "input"));
  }
  if (!valid({"slide", "title", "body", "notes"}) || (!has("title") && !has("body") && !has("notes"))) return false;
  int slide = Index(*item, "slide");
  if (slide < 0) return false;
  if (!slide && !first) {
    auto added = doc.AddSlide(Field(change, "title"), Field(change, "body"));
    if (!added) return false;
    slide = int(*added) + 1;
  } else {
    if (!slide) slide = 1;
    if (has("title") && !doc.SetSlideTitle(slide - 1, Field(change, "title"))) return false;
    if (has("body") && !doc.SetSlideBodyText(slide - 1, Field(change, "body"))) return false;
  }
  return !has("notes") || doc.SetSlideNotes(slide - 1, Field(change, "notes"));
}
} // namespace

std::optional<std::string> ReadOfficeText(const DirectoryBackend& backend, Directory directory, std::string path,
                                          std::int64_t offset, std::stop_token stop) {
  if (offset < 0 || offset > 1024LL * 1024 * 1024 || !backend.office_snapshot) return {};
  auto file = backend.office_snapshot(std::move(directory), path, stop);
  if (!file || stop.stop_requested()) return {};
  auto doc = DecodeOffice(path, file->text);
  if (!doc) return {};
  Page page{std::size_t(offset)};
  Extract(*doc, page, stop);
  if (page.skip || stop.stop_requested() || (!page.text.empty() && (page.text.front() & 0xc0) == 0x80)) return {};
  std::string prefix = "Office version " + file->version + "\n";
  if (page.text.size() > Page::limit) {
    auto end = Page::limit;
    while (end && (page.text[end] & 0xc0) == 0x80) --end;
    page.text.resize(end);
    prefix += "More available with offset=" + std::to_string(offset + end) + "\n";
  }
  return prefix + page.text;
}

kit::JsonSchema OfficeSchema() {
  Json str{Object{{"type", Json{"string"}}}}, num{Object{{"type", Json{"integer"}}}};
  Object fields;
  for (auto key : {"block", "heading", "sheet", "row", "column", "slide"}) fields.emplace(key, num);
  for (auto key : {"text", "input", "add_sheet", "title", "body", "notes"}) fields.emplace(key, str);
  Json item{Object{{"type", Json{"object"}}, {"properties", Json{std::move(fields)}}, {"additionalProperties", Json{false}}}};
  Json changes{Object{{"type", Json{"array"}}, {"items", std::move(item)}}};
  Json mode{Object{{"type", Json{"string"}}, {"enum", Json{Json::Array{Json{"create"}, Json{"edit"}}}}}};
  Object properties{{"path", str}, {"folder", str}, {"version", str}, {"mode", mode}, {"changes", std::move(changes)}};
  return {Json{Object{{"type", Json{"object"}}, {"properties", Json{std::move(properties)}},
      {"required", Json{Json::Array{Json{"path"}, Json{"mode"}, Json{"changes"}}}}, {"additionalProperties", Json{false}}}}};
}

std::optional<OfficeChange> BuildOffice(const DirectoryBackend& backend, Directory directory, std::string version,
                                        Json args, std::stop_token stop) {
  const auto path = Field(args, "path");
  const bool create = version.empty();
  if (!WorkspaceAccess::ValidPath(path) || Field(args, "mode") != (create ? "create" : "edit") ||
      Field(args, "version") != version || stop.stop_requested()) return {};
  const auto* object = std::get_if<Object>(&args.value);
  if (!object || !object->contains("changes")) return {};
  const auto* changes = std::get_if<Json::Array>(&object->at("changes").value);
  if (!changes || changes->empty() || changes->size() > 1024) return {};
  try {
    std::optional<OfficeDocument> doc;
    if (create) {
      const auto title = path.substr(path.rfind('/') + 1, path.size() - (path.rfind('/') + 1) - 5);
      switch (Format(path)) {
        case DocumentFormat::Docx: doc = OfficeDocument::CreateWord(title); break;
        case DocumentFormat::Xlsx: doc = OfficeDocument::CreateWorkbook(title); break;
        case DocumentFormat::Pptx: doc = OfficeDocument::CreatePresentation(title); break;
        default: return {};
      }
    } else {
      auto file = backend.office_snapshot(std::move(directory), path, stop);
      if (!file || file->version != version) return {};
      doc = DecodeOffice(path, file->text);
    }
    if (!doc) return {};
    OfficeChange result;
    bool first = create;
    for (const auto& change : *changes) {
      if (stop.stop_requested() || !Apply(*doc, change, first, result.summary)) return {};
      first = false;
    }
    auto bytes = EncodeOffice(*doc);
    if (!bytes || stop.stop_requested()) return {};
    result.bytes = std::move(*bytes);
    return result;
  } catch (const std::exception&) {
    return {};
  }
}
} // namespace workspace
} // namespace ariamist
#endif
