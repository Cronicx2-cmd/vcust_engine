#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

class InputManager;

class DeveloperConsole {
public:
    using CommandCallback = std::function<void(const std::vector<std::string>&)>;
    struct Command { std::string name, description; CommandCallback execute; };

    void registerCommand(std::string name, std::string description, CommandCallback callback);
    void update(InputManager& input);
    void print(std::string line);
    void clearOutput();
    void toggle();
    void close();

    bool visible() const { return visible_; }
    const std::vector<std::string>& output() const { return output_; }
    const std::string& input() const { return input_; }
    const std::vector<Command>& commands() const { return commands_; }

private:
    void executeInput();
    static std::vector<std::string> split(std::string_view text);
    bool visible_{false};
    std::string input_;
    std::vector<std::string> output_;
    std::vector<std::string> history_;
    std::size_t historyCursor_{0};
    std::vector<Command> commands_;
};
