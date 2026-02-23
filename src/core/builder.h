#pragma once
#include <string>
#include <functional>
#include "codegen.h"

struct BuildConfig {
    std::string jarPath;
    std::string dllPath;
    std::string mainClass;
    std::string cmakePath;
    bool enableLogging = true;
};
struct BuildResult {
    bool success = false;
    std::string error;
    std::string output;
};
struct JarAnalysis {
    bool valid = false;
    bool isValidMod = false;
    bool hasMixins = false;
    std::string platform;
    std::string version;
    std::string mainClass;
    std::string jdk;
    int classCount = 0;
    int mixinCount = 0;
    std::vector<std::string> skippedClasses;
};

class Builder {
public:
    using ProgressCallback = std::function<void(float, const std::string&)>;
    BuildResult build(const BuildConfig& cfg, ProgressCallback progress = nullptr);
    static JarAnalysis analyzeJar(const std::string& jarPath);
    static bool findCMake(std::string& path);
private:
    std::string generateCMakeLists(const std::string& projectName);
    bool runCMakeConfigure(const std::string& cmakePath, const std::string& buildDir, std::string& error);
    bool runCMakeBuild(const std::string& cmakePath, const std::string& buildDir, std::string& error);
};