#pragma once
#include <expected>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "catalyst/utils/result.hpp"

namespace catalyst {

struct ProcessOutput {
    int exit_code = -1;
    std::string stdout_output;
    std::string stderr_output;
};

class IProcessExecutor {
public:
    virtual ~IProcessExecutor() = default;

    virtual Result<std::future<int>>
    processExec(std::vector<std::string> &&args,
                std::optional<std::string> working_dir = std::nullopt,
                std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                bool silent = false) = 0;

    virtual Result<std::string>
    processExecStdout(const std::vector<std::string> &args,
                      const std::optional<std::string> &working_dir = std::nullopt,
                      const std::optional<std::unordered_map<std::string, std::string>> &env = std::nullopt) = 0;

    virtual Result<ProcessOutput>
    processExecCaptured(std::vector<std::string> &&args,
                        std::optional<std::string> working_dir = std::nullopt,
                        std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                        bool tee_to_console = true) {
        auto proc = processExec(std::move(args), std::move(working_dir), std::move(env), !tee_to_console);
        if (!proc)
            return std::unexpected(proc.error());
        return ProcessOutput{.exit_code = proc->get(), .stdout_output = {}, .stderr_output = {}};
    }
};

class ProcessExecutor : public IProcessExecutor {
public:
    Result<std::future<int>> processExec(std::vector<std::string> &&args,
                                         std::optional<std::string> working_dir = std::nullopt,
                                         std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                                         bool silent = false) override;

    Result<std::string>
    processExecStdout(const std::vector<std::string> &args,
                      const std::optional<std::string> &working_dir = std::nullopt,
                      const std::optional<std::unordered_map<std::string, std::string>> &env = std::nullopt) override;

    Result<ProcessOutput>
    processExecCaptured(std::vector<std::string> &&args,
                        std::optional<std::string> working_dir = std::nullopt,
                        std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                        bool tee_to_console = true) override;
};

// Dependency injection accessors
IProcessExecutor &getProcessExecutor();
void setProcessExecutor(std::shared_ptr<IProcessExecutor> executor);

// Legacy free functions for backwards compatibility (optional, but good to keep until full refactor)
Result<std::future<int>> processExec(std::vector<std::string> &&args,
                                     std::optional<std::string> working_dir = std::nullopt,
                                     std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                                     bool silent = false);

Result<std::string>
processExecStdout(const std::vector<std::string> &args,
                  const std::optional<std::string> &working_dir = std::nullopt,
                  const std::optional<std::unordered_map<std::string, std::string>> &env = std::nullopt);

Result<ProcessOutput>
processExecCaptured(std::vector<std::string> &&args,
                    std::optional<std::string> working_dir = std::nullopt,
                    std::optional<std::unordered_map<std::string, std::string>> env = std::nullopt,
                    bool tee_to_console = true);

} // namespace catalyst
