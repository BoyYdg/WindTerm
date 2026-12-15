#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char* kRuleText = "| (?:3008;.*?) # OSC3008 systemd context, Ignored";
constexpr const char* kBackupSuffix = ".osc3008-backup";
constexpr const char* kTemporarySuffix = ".osc3008-tmp";

std::string pathText(const fs::path& path) {
    return path.u8string();
}

std::string readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot open " + pathText(path));
    }
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    if (!input.good() && !input.eof()) {
        throw std::runtime_error("Cannot read " + pathText(path));
    }
    return content;
}

void writeNewFile(const fs::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("Cannot create " + pathText(path));
    }
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.close();
    if (!output) {
        throw std::runtime_error("Cannot write " + pathText(path));
    }
}

void replaceAtomically(const fs::path& target, const std::string& content) {
    fs::path temporary = target;
    temporary += kTemporarySuffix;
    writeNewFile(temporary, content);
    if (!MoveFileExW(temporary.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw std::runtime_error("Cannot replace " + pathText(target) +
                                 " (Windows error " + std::to_string(error) + ")");
    }
}

fs::path backupPathFor(const fs::path& termFile) {
    fs::path backup = termFile;
    backup += kBackupSuffix;
    return backup;
}

struct PatchPlan {
    fs::path file;
    std::string original;
    std::string updated;
    bool alreadyPatched = false;
};

PatchPlan makePlan(const fs::path& file) {
    PatchPlan plan;
    plan.file = file;
    plan.original = readFile(file);
    plan.updated = plan.original;

    const std::string marker = kRuleText;
    if (plan.original.find(marker) != std::string::npos) {
        plan.alreadyPatched = true;
        return plan;
    }

    const std::size_t osc = plan.original.find("| (?&OSC) (");
    if (osc == std::string::npos) {
        throw std::runtime_error("No OSC block in " + pathText(file));
    }

    const std::string stOrBel = "\t\t\t) ((?&ST)|(?&BEL))";
    const std::string stOnly = "\t\t\t) (?&ST)";
    const std::size_t stOrBelPosition = plan.original.find(stOrBel, osc);
    const std::size_t stOnlyPosition = plan.original.find(stOnly, osc);
    std::size_t closing = std::string::npos;
    if (stOrBelPosition != std::string::npos) {
        closing = stOrBelPosition;
    }
    if (stOnlyPosition != std::string::npos &&
        (closing == std::string::npos || stOnlyPosition < closing)) {
        closing = stOnlyPosition;
    }
    if (closing == std::string::npos) {
        throw std::runtime_error("Unrecognized OSC block ending in " + pathText(file));
    }

    const std::string newline = plan.original.find("\r\n") != std::string::npos
                                    ? "\r\n"
                                    : "\n";
    plan.updated.insert(closing, std::string("\t\t\t") + kRuleText + newline);
    return plan;
}

std::vector<fs::path> discoverTermFiles(const fs::path& installDir) {
    const fs::path termsDir = installDir / "terminal" / "terms";
    if (!fs::is_directory(termsDir)) {
        throw std::runtime_error("Not a WindTerm installation: " + pathText(installDir));
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(termsDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".term") {
            continue;
        }
        const std::string content = readFile(entry.path());
        if (content.find("| (?&OSC) (") != std::string::npos) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        throw std::runtime_error("No OSC-capable .term files found in " +
                                 pathText(termsDir));
    }
    return files;
}

std::vector<PatchPlan> makePlans(const fs::path& installDir) {
    std::vector<PatchPlan> plans;
    for (const auto& file : discoverTermFiles(installDir)) {
        plans.push_back(makePlan(file));
    }
    return plans;
}

std::size_t applyFix(const fs::path& installDir, bool quiet = false) {
    const auto plans = makePlans(installDir);
    std::size_t changed = 0;
    for (const auto& plan : plans) {
        if (plan.alreadyPatched) {
            if (!quiet) {
                std::cout << "[OK]       " << pathText(plan.file.filename()) << '\n';
            }
            continue;
        }

        const fs::path backup = backupPathFor(plan.file);
        if (!fs::exists(backup)) {
            fs::copy_file(plan.file, backup, fs::copy_options::none);
        }
        replaceAtomically(plan.file, plan.updated);
        ++changed;
        if (!quiet) {
            std::cout << "[PATCHED]  " << pathText(plan.file.filename())
                      << " (backup: " << pathText(backup.filename()) << ")\n";
        }
    }
    return changed;
}

std::size_t restoreBackups(const fs::path& installDir) {
    const auto files = discoverTermFiles(installDir);
    std::size_t restored = 0;
    for (const auto& file : files) {
        const fs::path backup = backupPathFor(file);
        if (!fs::exists(backup)) {
            std::cout << "[NO BACKUP] " << pathText(file.filename()) << '\n';
            continue;
        }
        replaceAtomically(file, readFile(backup));
        ++restored;
        std::cout << "[RESTORED] " << pathText(file.filename()) << '\n';
    }
    return restored;
}

fs::path executableDirectory() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return fs::current_path();
    }
    return fs::path(std::wstring(buffer.data(), length)).parent_path();
}

std::string environmentVariable(const char* name) {
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return {};
    }
    const std::string result(value, length == 0 ? 0 : length - 1);
    std::free(value);
    return result;
}

fs::path defaultInstallDirectory() {
    std::vector<fs::path> candidates;
    candidates.push_back(executableDirectory());
    candidates.emplace_back(L"D:\\Program Files (x86)\\WindTerm_2.7.0");
    const std::string programFilesX86 = environmentVariable("ProgramFiles(x86)");
    if (!programFilesX86.empty()) {
        candidates.push_back(fs::path(programFilesX86) / "WindTerm_2.7.0");
    }
    const std::string programFiles = environmentVariable("ProgramFiles");
    if (!programFiles.empty()) {
        candidates.push_back(fs::path(programFiles) / "WindTerm_2.7.0");
    }

    for (const auto& candidate : candidates) {
        if (fs::exists(candidate / "WindTerm.exe") &&
            fs::is_directory(candidate / "terminal" / "terms")) {
            return candidate;
        }
    }
    throw std::runtime_error(
        "WindTerm was not found. Use --dir <WindTerm installation directory>.");
}

void selfTest() {
    const std::regex rule("\\x1b\\]3008;.*?(?:\\x1b\\\\|\\x07)");
    const std::string stSample =
        "\x1b]3008;start=e4df6a13-d3c0-444d-bb85-40b9322835ad;"
        "type=shell;cwd=/home/dev/fsmgw_scripts\x1b\\";
    const std::string belSample =
        "\x1b]3008;end=e4df6a13-d3c0-444d-bb85-40b9322835ad;exit=success\x07";
    std::smatch match;
    if (!std::regex_search(stSample, match, rule) || match.str() != stSample ||
        !std::regex_search(belSample, match, rule) || match.str() != belSample) {
        throw std::runtime_error("Self-test: OSC 3008 ST/BEL sample mismatch");
    }

    const fs::path root = fs::temp_directory_path() /
                          ("WindTermOsc3008Fix-test-" +
                           std::to_string(GetCurrentProcessId()));
    const fs::path terms = root / "terminal" / "terms";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(terms);

    try {
        const std::string xterm =
            "{\r\n\t\"input\": {\r\n\t\t\"match\": \"(?x)\"\r\n"
            "\t\t| (?&OSC) (\"\r\n"
            "\t\t\t  (?<SetWindowTitle> 2; (?<name> .*?))\r\n"
            "\t\t\t) ((?&ST)|(?&BEL))\r\n\t}\r\n}\r\n";
        const std::string vt520 =
            "{\n\t\"input\": {\n\t\t\"match\": \"(?x)\"\n"
            "\t\t| (?&OSC) (\"\n"
            "\t\t\t  (?<SetWindowTitle> 21; (?<name> .*?))\n"
            "\t\t\t) (?&ST)\n\t}\n}\n";
        writeNewFile(terms / "xterm-256color.term", xterm);
        writeNewFile(terms / "vt520.term", vt520);
        writeNewFile(terms / "vt100.term", "{}\n");

        if (applyFix(root, true) != 2) {
            throw std::runtime_error("Self-test: expected two patched files");
        }
        if (readFile(terms / "xterm-256color.term").find(kRuleText) ==
                std::string::npos ||
            readFile(terms / "vt520.term").find(kRuleText) == std::string::npos) {
            throw std::runtime_error("Self-test: OSC 3008 rule was not inserted");
        }
        if (readFile(backupPathFor(terms / "xterm-256color.term")) != xterm ||
            readFile(backupPathFor(terms / "vt520.term")) != vt520) {
            throw std::runtime_error("Self-test: backup content differs");
        }
        if (applyFix(root, true) != 0) {
            throw std::runtime_error("Self-test: patching is not idempotent");
        }
        if (restoreBackups(root) != 2 ||
            readFile(terms / "xterm-256color.term") != xterm ||
            readFile(terms / "vt520.term") != vt520) {
            throw std::runtime_error("Self-test: restore did not recover originals");
        }

        fs::remove_all(root, ignored);
        std::cout << "Self-test passed: patch, idempotence, backup, and restore.\n";
    } catch (...) {
        fs::remove_all(root, ignored);
        throw;
    }
}

void printUsage(const char* program) {
    std::cout
        << "WindTerm OSC 3008 display fix\n\n"
        << "Usage:\n"
        << "  " << program << " [--dir <WindTerm directory>]\n"
        << "  " << program << " --check [--dir <WindTerm directory>]\n"
        << "  " << program << " --restore [--dir <WindTerm directory>]\n"
        << "  " << program << " --self-test\n\n"
        << "Default action backs up and patches every OSC-capable .term file.\n"
        << "Restart WindTerm after patching or restoring.\n";
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        enum class Action { Apply, Check, Restore, SelfTest, Help };
        Action action = Action::Apply;
        fs::path installDir;
        bool explicitDir = false;

        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--dir" && i + 1 < argc) {
                installDir = fs::path(argv[++i]);
                explicitDir = true;
            } else if (argument == "--check") {
                action = Action::Check;
            } else if (argument == "--restore") {
                action = Action::Restore;
            } else if (argument == "--self-test") {
                action = Action::SelfTest;
            } else if (argument == "--help" || argument == "-h") {
                action = Action::Help;
            } else {
                printUsage(argv[0]);
                return 3;
            }
        }

        if (action == Action::Help) {
            printUsage(argv[0]);
            return 0;
        }
        if (action == Action::SelfTest) {
            selfTest();
            return 0;
        }
        if (!explicitDir) {
            installDir = defaultInstallDirectory();
        }
        std::cout << "WindTerm directory: " << pathText(installDir) << '\n';

        if (action == Action::Check) {
            const auto plans = makePlans(installDir);
            std::size_t pending = 0;
            for (const auto& plan : plans) {
                std::cout << (plan.alreadyPatched ? "[OK]       " : "[NEEDS FIX] ")
                          << pathText(plan.file.filename()) << '\n';
                pending += plan.alreadyPatched ? 0 : 1;
            }
            if (pending != 0) {
                std::cout << pending << " file(s) need the OSC 3008 fix.\n";
                return 2;
            }
            std::cout << "All OSC-capable terminal definitions are patched.\n";
            return 0;
        }

        if (action == Action::Restore) {
            const std::size_t restored = restoreBackups(installDir);
            if (restored == 0) {
                std::cout << "No backups were restored.\n";
                return 2;
            }
            std::cout << "Restored " << restored
                      << " file(s). Restart WindTerm and open a new session.\n";
            return 0;
        }

        const std::size_t changed = applyFix(installDir);
        std::cout << (changed == 0 ? "No changes were needed.\n"
                                   : "Patch completed successfully.\n")
                  << "Restart WindTerm and open a new session for the fix to take effect.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
