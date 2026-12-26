#if ARIAMIST_DESKTOP
#include <app_resources.h>
#include "ui/design.h"
#include "ui/preview.h"

#include <huxerui/office.h>
#ifndef __APPLE__
#include <huxerui/pdf.h>
#endif

#include <span>

namespace ariamist {
using namespace huxerui;
namespace {

struct Document {
#ifndef __APPLE__
  std::optional<pdf::PdfDocument> pdf;
#endif
  std::optional<office::OfficeDocument> office;
};

std::shared_ptr<Document> ParseDocument(std::shared_ptr<const FileContent> file) {
  const auto bytes = std::as_bytes(std::span(file->bytes.data(), file->bytes.size()));
  try {
    auto doc = std::make_shared<Document>();
#ifndef __APPLE__
    if (file->format.kind == PreviewKind::Pdf) {
      doc->pdf = pdf::PdfDocument::FromBytes(bytes);
      return doc;
    }
#endif
    auto parsed = office::OfficeDocument::Open(bytes);
    if (!parsed.Succeeded()) return {};
    doc->office.emplace(std::move(parsed).Value());
    return doc;
  } catch (const std::exception&) {
    return {};
  }
}

View PageControls(int index, int count, std::function<void(int)> go) {
  return Row {
    ActionIcon(app::images::ic_arrow_left, app::strings::files_previous,
               [go, index] { go(index - 1); }, false, index > 0, "preview-previous"),
    Text(std::to_string(index + 1) + " / " + std::to_string(count), TextRole::Label),
    ActionIcon(app::images::ic_arrow_right, app::strings::files_next,
               [go, index] { go(index + 1); }, false, index + 1 < count, "preview-next"),
  }.With(Spacing(8.0F), MainAlign(MainAxisAlignment::Center), CrossAlign(CrossAxisAlignment::Center));
}

#ifdef __APPLE__
[[huxerui::composable]]
View MacPdfPreview(std::shared_ptr<const FileContent> file) {
  auto index = UseState(0);
  auto tasks = UseTaskScope();
  auto page = UseState(std::shared_ptr<MacPdfPage>{});
  auto failed = UseState(false);
  Lifecycle([tasks, file, page, failed, number = index.Get()] {
    auto worker = tasks.Launch([file, page, failed, number]() -> Task<void> {
      auto result = co_await RunWorker(RenderMacPdf, file, number);
      failed = !result;
      if (result) page = std::move(result);
    });
    return [worker] { worker.Cancel(); };
  }, file, index.Get());
  if (failed.Get()) return StatusBanner(BannerTone::Error, app::strings::files_unreadable);
  if (!page.Get()) return ProgressCircle().With(Frame{.width = 18.0F, .height = 18.0F});
  return Column {
    PageControls(index.Get(), page.Get()->pages, [index](int i) { index = i; }),
    Image(page.Get()->image).Fit(ImageFit::Contain).With(Grow(), ClipChildren()),
  }.With(Spacing(6.0F), Padding(6.0F), CrossAlign(CrossAxisAlignment::Stretch), Grow());
}
#else
[[huxerui::composable]]
View PdfPreview(pdf::PdfDocument doc) {
  auto index = UseState(0);
  auto session = pdf::UsePdf(pdf::PdfSource(std::move(doc)), {.page = index.Get()});
  const auto page = session.Snapshot();
  if (page.error) return StatusBanner(BannerTone::Error, app::strings::files_unreadable);
  return Column {
    PageControls(index.Get(), page.metadata ? page.metadata->pages : 1, [index](int i) { index = i; }),
    pdf::PdfPage(session).With(Grow(), ClipChildren()),
  }.With(Spacing(6.0F), Padding(6.0F), CrossAlign(CrossAxisAlignment::Stretch), Grow());
}

#endif

View OfficePreview(office::OfficeController controller) {
  using namespace office;
  switch (controller.Format()) {
    case DocumentFormat::Docx:
      return WordCanvasView(controller, {.editable = false, .show_ruler = false}).With(Grow());
    case DocumentFormat::Xlsx:
      return Column {
        SpreadsheetGridView(controller, {.editable = false}).With(Grow()),
        SpreadsheetTabBar(controller, false),
      }.With(CrossAlign(CrossAxisAlignment::Stretch), Grow());
    case DocumentFormat::Pptx: {
      const auto slides = controller.Presentation();
      const auto count = controller.Document()->AsPresentation()->slides.size();
      if (!count) break;
      return Column {
        PageControls(static_cast<int>(slides.ActiveSlideIndex()), static_cast<int>(count),
                     [slides](int i) { slides.SetActiveSlide(i); }),
        SlideStageView(controller, false).With(Grow()),
      }.With(CrossAlign(CrossAxisAlignment::Stretch), Grow());
    }
    default: break;
  }
  return StatusBanner(BannerTone::Error, app::strings::files_unreadable);
}

} // namespace

[[huxerui::composable]]
View DocumentPreview(std::shared_ptr<const FileContent> file) {
  auto tasks = UseTaskScope();
#ifdef __APPLE__
  if (file->format.kind == PreviewKind::Pdf) return MacPdfPreview(file);
#endif
  auto controller = office::UseOfficeController();
  auto document = UseState(std::shared_ptr<Document>{});
  auto failed = UseState(false);
  Lifecycle([tasks, controller, file, document, failed] {
    auto worker = tasks.Launch([controller, file, document, failed]() -> Task<void> {
      auto parsed = co_await RunWorker(ParseDocument, file);
      if (!parsed) {
        failed = true;
        co_return;
      }
      if (parsed->office) {
        controller.Load(std::move(*parsed->office));
        parsed->office.reset();
        if (controller.Format() == office::DocumentFormat::Docx)
          controller.Word().SetLayoutMode(office::WordLayoutMode::WebFlow);
      }
      document = std::move(parsed);
    });
    return [worker] { worker.Cancel(); };
  }, file);
  if (failed.Get()) return StatusBanner(BannerTone::Error, app::strings::files_unreadable);
  if (!document.Get()) return ProgressCircle().With(Frame{.width = 18.0F, .height = 18.0F});
#ifndef __APPLE__
  if (document.Get()->pdf) return PdfPreview(*document.Get()->pdf);
#endif
  return OfficePreview(controller);
}

} // namespace ariamist
#endif
