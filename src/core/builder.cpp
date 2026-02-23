#include "builder.h"
#include "jar.h"
#include "codegen.h"
#include "../include/jni.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <ctime>
#include <algorithm>
#include <vector>
#include <cstdlib>

static std::string runCommand(const std::string& cmd, const std::string& dir, DWORD& exitCode) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE hRead, hWrite;
    CreatePipe(&hRead, &hWrite, &sa, 0);
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = {sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    PROCESS_INFORMATION pi;
    std::string cmdLine = "cmd /c cd /d \"" + dir + "\" && " + cmd;
    if (!CreateProcessA(nullptr, cmdLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(hRead);
        CloseHandle(hWrite);
        exitCode = 1;
        return "Failed to start process";
    }
    CloseHandle(hWrite);
    std::string output;
    char buf[4096];
    DWORD bytesRead;
    while (ReadFile(hRead, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buf[bytesRead] = 0;
        output += buf;
    }
    CloseHandle(hRead);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return output;
}

BuildResult Builder::build(const BuildConfig& cfg, ProgressCallback progress) {
    BuildResult result;
    auto report = [&](float p, const std::string& s) { if (progress) progress(p, s); };

    try {
        report(0.05f, "Opening JAR...");
        Jar jar;
        if (!jar.open(cfg.jarPath)) {
            result.error = "Failed open JAR";
            return result;
        }

        report(0.1f, "Reading classes...");
        auto classes = jar.getClasses();
        if (classes.empty()) {
            result.error = "No classes found";
            jar.close();
            return result;
        }

        std::string entryPoint = cfg.mainClass;
        if (entryPoint.empty()) entryPoint = jar.getMainClass();
        if (entryPoint.empty()) {
            result.error = "Entry point not found";
            jar.close();
            return result;
        }

        std::string jdkVersion = jar.getJdkVersion();
        report(0.15f, "JDK " + jdkVersion);

        std::string version;
        std::string platform = jar.getPlatform(version);

        report(0.2f, "Getting Fabric entrypoints...");
        auto fabricEntrypoints = jar.getFabricEntrypoints();

        report(0.3f, "Generating code...");
        CodeGen codegen;
        CodeGenConfig codegenConfig;
        codegenConfig.enableUnload = true;
        codegenConfig.enableLogging = cfg.enableLogging;
        codegenConfig.fabricEntrypoints = fabricEntrypoints;

        std::string code = codegen.generate(classes, entryPoint, platform, codegenConfig);
        jar.close();

        report(0.4f, "Creating build dir...");
        std::filesystem::path dllDir = std::filesystem::path(cfg.dllPath).parent_path();
        if (dllDir.empty()) dllDir = std::filesystem::current_path();
        std::string tmpDir = (dllDir / ("jtd_tmp_" + std::to_string(time(nullptr)))).string();
        std::filesystem::create_directories(tmpDir);

        std::ofstream(tmpDir + "/source.cpp", std::ios::binary) << code;

        report(0.45f, "Writing JNI headers...");
        std::filesystem::create_directories(tmpDir + "/jni_headers");

        std::ofstream(tmpDir + "/jni_headers/jni.h", std::ios::binary).write(
            reinterpret_cast<const char*>(jni_h), static_cast<std::streamsize>(jni_h_size));
        std::ofstream(tmpDir + "/jni_headers/jni_md.h", std::ios::binary).write(
            reinterpret_cast<const char*>(jni_md_h), static_cast<std::streamsize>(jni_md_h_size));

        report(0.5f, "Generating CMakeLists...");
        std::string projectName = "m" + std::to_string(time(nullptr) % 1000000);
        std::ofstream(tmpDir + "/CMakeLists.txt") << generateCMakeLists(projectName);

        report(0.55f, "Checking CMake...");
        std::string cmakeExe = cfg.cmakePath + "/bin/cmake.exe";
        if (!std::filesystem::exists(cmakeExe)) {
            result.error = "CMake not found at: " + cmakeExe;
            return result;
        }

        report(0.6f, "Configuring CMake...");
        std::string error;
        if (!runCMakeConfigure(cfg.cmakePath, tmpDir, error)) {
            result.error = error;
            return result;
        }

        report(0.8f, "Building DLL...");
        if (!runCMakeBuild(cfg.cmakePath, tmpDir, error)) {
            result.error = error;
            return result;
        }

        report(0.9f, "Copying output...");
        std::vector<std::string> possiblePaths = {
            tmpDir + "/build/lib/" + projectName + ".dll",
            tmpDir + "/" + projectName + ".dll",
            tmpDir + "/Release/" + projectName + ".dll",
            tmpDir + "/build/lib/Release/" + projectName + ".dll"
        };
        std::string dllPath;
        for (auto& p : possiblePaths)
            if (std::filesystem::exists(p)) { dllPath = p; break; }
        if (dllPath.empty()) {
            result.error = "DLL not created";
            return result;
        }

        std::filesystem::copy(dllPath, cfg.dllPath, std::filesystem::copy_options::overwrite_existing);

        try { std::filesystem::remove_all(tmpDir); } catch (...) {}

        report(1.0f, "Done!");
        result.success = true;
        result.output = cfg.dllPath;
        return result;
    } catch (const std::exception& e) {
        result.error = e.what();
        return result;
    }
}

std::string Builder::generateCMakeLists(const std::string& projectName) {
    std::stringstream ss;
    ss << "cmake_minimum_required(VERSION 3.12)\nproject(" << projectName << " CXX)\n";
    ss << "set(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\nset(CMAKE_BUILD_TYPE Release)\n\n";
    ss << "set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/build/lib)\n";
    ss << "set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/build/lib)\n";
    ss << "set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/build/lib)\n\n";
    ss << "foreach(OUTPUTCONFIG ${CMAKE_CONFIGURATION_TYPES})\nstring(TOUPPER ${OUTPUTCONFIG} OUTPUTCONFIG)\n";
    ss << "set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${PROJECT_SOURCE_DIR}/build/lib)\n";
    ss << "set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${PROJECT_SOURCE_DIR}/build/lib)\n";
    ss << "set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${OUTPUTCONFIG} ${PROJECT_SOURCE_DIR}/build/lib)\nendforeach()\n\n";
    ss << "if(MSVC)\nstring(REPLACE \"/RTC1\" \"\" CMAKE_CXX_FLAGS_DEBUG \"${CMAKE_CXX_FLAGS_DEBUG}\")\n";
    ss << "string(REPLACE \"/MDd\" \"/MT\" CMAKE_CXX_FLAGS_DEBUG \"${CMAKE_CXX_FLAGS_DEBUG}\")\n";
    ss << "string(REPLACE \"/MD\" \"/MT\" CMAKE_CXX_FLAGS_RELEASE \"${CMAKE_CXX_FLAGS_RELEASE}\")\n";
    ss << "set(CMAKE_CXX_FLAGS \"${CMAKE_CXX_FLAGS} /O2 /Oi /Ot /GL /GS- /Gy /MT /DNDEBUG /GR- /EHa /std:c++20\")\n";
    ss << "set(CMAKE_SHARED_LINKER_FLAGS \"${CMAKE_SHARED_LINKER_FLAGS} /OPT:REF /OPT:ICF /LTCG /DYNAMICBASE:NO /NXCOMPAT:NO\")\n";
    ss << "set(CMAKE_MSVC_RUNTIME_LIBRARY \"MultiThreaded\")\nendif()\n\n";
    ss << "include_directories(\"${PROJECT_SOURCE_DIR}/jni_headers\")\n";
    ss << "add_library(" << projectName << " SHARED source.cpp)\n";
    ss << "set_target_properties(" << projectName << " PROPERTIES PREFIX \"\" OUTPUT_NAME \"" << projectName << "\" SUFFIX \".dll\")\n";
    return ss.str();
}

bool Builder::runCMakeConfigure(const std::string& cmakePath, const std::string& buildDir, std::string& error) {
    std::string cmakeExe = cmakePath + "/bin/cmake.exe";
    if (!std::filesystem::exists(cmakeExe)) cmakeExe = cmakePath + "/bin/cmake";
    if (!std::filesystem::exists(cmakeExe)) {
        error = "cmake.exe not found at: " + cmakePath;
        return false;
    }

    std::string cmd = "\"" + cmakeExe + "\" CMakeLists.txt";
    DWORD exitCode;
    std::string output = runCommand(cmd, buildDir, exitCode);
    if (exitCode != 0) {
        error = "CMake configure failed:\n" + output;
        if (error.size() > 800) error = error.substr(0, 800) + "...";
        return false;
    }
    return true;
}

bool Builder::runCMakeBuild(const std::string& cmakePath, const std::string& buildDir, std::string& error) {
    std::string cmakeExe = cmakePath + "/bin/cmake.exe";
    if (!std::filesystem::exists(cmakeExe)) cmakeExe = cmakePath + "/bin/cmake";
    std::string cmd = "\"" + cmakeExe + "\" --build . --config Release";
    DWORD exitCode;
    std::string output = runCommand(cmd, buildDir, exitCode);
    if (exitCode != 0) {
        error = "Build failed:\n" + output;
        if (error.size() > 800) error = error.substr(0, 800) + "...";
        return false;
    }
    return true;
}

JarAnalysis Builder::analyzeJar(const std::string& jarPath) {
    JarAnalysis result;
    Jar jar;
    if (!jar.open(jarPath)) return result;

    result.valid = true;
    result.isValidMod = jar.isValidMod();
    result.hasMixins = jar.hasMixins();
    result.platform = jar.getPlatform(result.version);
    result.mainClass = jar.getMainClass();
    result.jdk = jar.getJdkVersion();
    result.classCount = jar.getClassCount();
    result.mixinCount = jar.getMixinCount();
    result.skippedClasses = jar.getSkippedClasses();

    jar.close();
    return result;
}

bool Builder::findCMake(std::string& path) {
    std::vector<std::string> paths = {"C:/Program Files/CMake", "C:/Program Files (x86)/CMake"};
    const char* env = std::getenv("CMAKE_ROOT");
    if (env) paths.insert(paths.begin(), env);
    for (auto& p : paths)
        if (std::filesystem::exists(p + "/bin/cmake.exe")) { path = p; return true; }
    return false;
}