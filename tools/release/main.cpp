#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

#if ARIAMIST_USE_MODULES
import ariamist.release;
#else
#include "manifest.h"
#endif

#ifdef _MSC_VER
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
  try {
    namespace fs = std::filesystem;
    if (argc >= 5 && argc % 2 == 1 && fs::path(argv[1]) == "prepare") {
      std::vector<ariamist::release::Input> packages;
      for (int i = 3; i < argc; i += 2) packages.push_back({argv[i], argv[i + 1]});
      ariamist::release::Prepare(argv[2], packages);
    } else if (argc == 4 && fs::path(argv[1]) == "finalize") {
      ariamist::release::Finalize(argv[2], fs::path(argv[3]).string());
    } else {
      throw std::runtime_error("Usage: ariamist_release prepare DIR PACKAGE BUILD_REPORT [PACKAGE BUILD_REPORT ...]\n"
                               "       ariamist_release finalize DIR BASE64_PUBLIC_KEY");
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
