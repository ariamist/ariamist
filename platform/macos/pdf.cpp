#include "ui/preview.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>

namespace ariamist {
namespace {

template <class T, class Release = decltype(&CFRelease)>
auto Owned(T ref, Release release = CFRelease) {
  return std::unique_ptr<std::remove_pointer_t<T>, Release>(ref, release);
}

} // namespace

// Quartz keeps macOS 12 supported without a newer PDFium runtime. Render only the selected page.
std::shared_ptr<MacPdfPage> RenderMacPdf(std::shared_ptr<const FileContent> file, int index) {
  auto data = Owned(CGDataProviderCreateWithData(nullptr, file->bytes.data(), file->bytes.size(), nullptr), CGDataProviderRelease);
  if (!data) return {};
  auto document = Owned(CGPDFDocumentCreateWithProvider(data.get()), CGPDFDocumentRelease);
  if (!document || !CGPDFDocumentIsUnlocked(document.get())) return {};
  const auto count = CGPDFDocumentGetNumberOfPages(document.get());
  if (index < 0 || static_cast<std::size_t>(index) >= count) return {};
  auto page = CGPDFDocumentGetPage(document.get(), static_cast<std::size_t>(index) + 1);
  if (!page) return {};
  auto size = CGPDFPageGetBoxRect(page, kCGPDFCropBox).size;
  if (CGPDFPageGetRotationAngle(page) % 180 != 0) std::swap(size.width, size.height);
  if (!std::isfinite(size.width) || !std::isfinite(size.height) || size.width <= 0 || size.height <= 0) return {};
  const auto scale = 1600.0 / std::max(size.width, size.height);
  const auto width = std::ceil(size.width * scale);
  const auto height = std::ceil(size.height * scale);
  if (!(width >= 1 && width <= 1601 && height >= 1 && height <= 1601)) return {};
  auto color = Owned(CGColorSpaceCreateDeviceRGB(), CGColorSpaceRelease);
  if (!color) return {};
  auto bitmap = Owned(CGBitmapContextCreate(nullptr, static_cast<size_t>(width), static_cast<size_t>(height),
                                            8, 0, color.get(), kCGImageAlphaNoneSkipLast), CGContextRelease);
  if (!bitmap) return {};
  const auto bounds = CGRectMake(0, 0, width, height);
  CGContextSetRGBFillColor(bitmap.get(), 1, 1, 1, 1);
  CGContextFillRect(bitmap.get(), bounds);
  CGContextConcatCTM(bitmap.get(), CGPDFPageGetDrawingTransform(page, kCGPDFCropBox, bounds, 0, true));
  CGContextDrawPDFPage(bitmap.get(), page);
  auto image = Owned(CGBitmapContextCreateImage(bitmap.get()), CGImageRelease);
  auto png = Owned(CFDataCreateMutable(nullptr, 0));
  if (!image || !png) return {};
  auto destination = Owned(CGImageDestinationCreateWithData(png.get(), CFSTR("public.png"), 1, nullptr));
  if (!destination) return {};
  CGImageDestinationAddImage(destination.get(), image.get(), nullptr);
  if (!CGImageDestinationFinalize(destination.get())) return {};
  const auto* start = reinterpret_cast<const std::byte*>(CFDataGetBytePtr(png.get()));
  return std::make_shared<MacPdfPage>(MacPdfPage{
      static_cast<int>(count), huxerui::ImageAsset::CopyEncoded({start, static_cast<size_t>(CFDataGetLength(png.get()))})});
}

} // namespace ariamist
