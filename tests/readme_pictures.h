// The README's pictures, and proof of where each came from. The tests' docs mode draws them on a PC with SteamVR and the
// real models, and writes each one's fingerprint in tests/readme_pictures.txt. test_hands refuses any picture in docs that
// isn't on the list, on every machine that builds this, so a picture drawn without the real models can't get in quietly.
// A recording or a picture drawn some other way: look at it closely, then add its line by hand (sha256sum prints it).
#pragma once
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>

#include "update.h"

namespace fh {

inline std::string pictureHash(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return update::sha256Hex(std::string(std::istreambuf_iterator<char>(in), {}));
}

// File name to fingerprint.
inline std::map<std::string, std::string> readmePictures(const std::filesystem::path& list) {
  std::map<std::string, std::string> out;
  std::ifstream in(list);
  std::string line, hash, name;
  while (std::getline(in, line)) {
    std::istringstream words(line);
    if (words >> hash >> name && hash.size() == 64) out[name] = hash;
  }
  return out;
}

// Puts a picture docs mode has just written on the list. `picture` is in docs, beside tests.
inline bool listReadmePicture(const std::filesystem::path& picture) {
  const std::filesystem::path list = std::filesystem::absolute(picture).parent_path().parent_path() / "tests" / "readme_pictures.txt";
  auto all = readmePictures(list);
  all[picture.filename().u8string()] = pictureHash(picture);
  std::ofstream out(list, std::ios::binary);
  for (const auto& p : all) out << p.second << "  " << p.first << "\n";
  return bool(out.flush());
}

}  // namespace fh
