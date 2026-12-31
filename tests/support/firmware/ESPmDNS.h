#pragma once
#include <cstring>
#include <string>
#include <vector>
struct MDNSFake
{
    std::vector<std::string> names; // every name tried
    std::string name;               // the one in use, if any
    bool works = true;
    // Like the real one, refuses an empty name
    bool begin(const char *requested) {
        names.push_back(requested);
        if (! works || std::strlen(requested) == 0) return false;
        name = requested;
        return true;
    }
    void end() { name.clear(); }
};
inline MDNSFake MDNS;
