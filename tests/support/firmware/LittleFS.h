#pragma once
#include <Arduino.h>
#include <cstring>
#include <map>
class File {
  public:
    bool valid = false, directory = false;
    std::string data, fileName;
    std::vector<std::string> entries; // a directory's files, by name
    size_t nextEntry = 0;
    explicit operator bool() const { return valid; }
    bool isDirectory() const { return directory; }
    File openNextFile() {
        File f;
        if (nextEntry < entries.size()) {
            f.valid = true;
            f.fileName = entries[nextEntry++];
        }
        return f;
    }
    const char *name() const { return fileName.c_str(); }
    size_t size() const { return data.size(); }
    size_t readBytes(char *buffer, size_t count) {
        count = std::min(count, data.size());
        std::memcpy(buffer, data.data(), count);
        return count;
    }
    void close() {}
};
struct LittleFSFake
{
    bool mounted = true;
    std::map<std::string, std::string> files;
    bool begin() { return mounted; }
    void end() {}
    File open(const char *path, const char * = "r") {
        File f;
        if (! mounted) return f;
        if (std::string(path) == "/") {
            f.valid = true;
            f.directory = true;
            for (const auto &file : files) f.entries.push_back(file.first.substr(1));
        } else if (files.count(path)) {
            f.valid = true;
            f.data = files[path];
        }
        return f;
    }
};
inline LittleFSFake LittleFS;
