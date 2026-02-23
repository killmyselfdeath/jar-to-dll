#pragma once
#include <string>
#include <vector>
#include <random>
#include <map>
#include <array>
#include "jar.h"

struct CodeGenConfig {
    bool enableUnload = true;
    bool enableLogging = true;
    std::vector<FabricEntrypoint> fabricEntrypoints;
};

class CodeGen {
public:
    CodeGen();
    std::string generate(const std::vector<JarEntry>& classes,
                         const std::string& entryPoint,
                         const std::string& platform,
                         const CodeGenConfig& config);

private:
    std::mt19937_64 rng;
    std::string rndName(int minLen = 8, int maxLen = 16);
};