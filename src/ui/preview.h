#pragma once

#include "workspace/preview.h"
#include <huxerui/huxerui.h>
#include <memory>
#include <string>

namespace ariamist {

struct FileContent {
  PreviewFormat format;
  std::string bytes;
  std::string path;
  std::string session;
  std::string root;
};

#if ARIAMIST_DESKTOP && defined(__APPLE__)
struct MacPdfPage {
  int pages;
  huxerui::ImageAsset image;
};
std::shared_ptr<MacPdfPage> RenderMacPdf(std::shared_ptr<const FileContent> file, int index);
#endif

#if ARIAMIST_DESKTOP
huxerui::View OfficeAction(std::string directory, std::string path, huxerui::State<std::string> open,
                           huxerui::State<int> epoch);
#endif

huxerui::View PreviewPane(std::shared_ptr<const FileContent> content);

} // namespace ariamist
