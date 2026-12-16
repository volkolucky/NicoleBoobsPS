#include "server.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 3) {
        std::cerr << "Usage: nicoleboobsPS <world.json> <versions.bundle>\n";
        return 2;
    }
    try {
        const std::filesystem::path manifest_path(argv[2]);
        const auto size = std::filesystem::file_size(manifest_path);
        if (size == 0 || size > 16 * 1024 * 1024) {
            throw std::runtime_error("Unexpected versions.bundle size");
        }
        std::ifstream input(manifest_path, std::ios::binary);
        std::string manifest(static_cast<std::size_t>(size), '\0');
        if (!input.read(manifest.data(), static_cast<std::streamsize>(manifest.size()))) {
            throw std::runtime_error("Cannot read versions.bundle");
        }
        hollow::serve(hollow::Settings::load(argv[1]), std::move(manifest));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
