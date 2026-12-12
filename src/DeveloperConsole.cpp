#include "DeveloperConsole.hpp"
#include "InputManager.hpp"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <cctype>
#include <sstream>

void DeveloperConsole::registerCommand(std::string name, std::string description, CommandCallback callback) {
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    commands_.push_back({std::move(name), std::move(description), std::move(callback)});
}

void DeveloperConsole::print(std::string line) {
    constexpr std::size_t maxLines = 96;
    output_.push_back(std::move(line));
    if (output_.size() > maxLines) output_.erase(output_.begin(), output_.begin() + (output_.size() - maxLines));
}

void DeveloperConsole::clearOutput() { output_.clear(); }
void DeveloperConsole::toggle() { visible_ = !visible_; if (visible_) historyCursor_ = history_.size(); }
void DeveloperConsole::close() { visible_ = false; input_.clear(); }

std::vector<std::string> DeveloperConsole::split(std::string_view text) {
    std::istringstream stream{std::string(text)};
    std::vector<std::string> tokens;
    for (std::string token; stream >> token;) tokens.push_back(std::move(token));
    return tokens;
}

void DeveloperConsole::executeInput() {
    const std::string submitted = input_;
    input_.clear();
    const std::vector<std::string> tokens = split(submitted);
    if (tokens.empty()) return;
    history_.push_back(submitted);
    historyCursor_ = history_.size();
    print("> " + submitted);
    std::string commandName = tokens.front();
    std::transform(commandName.begin(), commandName.end(), commandName.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const auto command = std::find_if(commands_.begin(), commands_.end(), [&](const Command& item) { return item.name == commandName; });
    if (command == commands_.end()) { print("Unknown command: " + commandName + " (type help)"); return; }
    try {
        command->execute({tokens.begin() + 1, tokens.end()});
    } catch (const std::exception& error) {
        print(std::string("Command failed: ") + error.what());
    }
}

void DeveloperConsole::update(InputManager& input) {
    if (!visible_) { input.consumeText(); return; }
    if (input.keyPressed(GLFW_KEY_ESCAPE)) { input_.clear(); input.consumeText(); return; }
    if (input.keyPressed(GLFW_KEY_ENTER) || input.keyPressed(GLFW_KEY_KP_ENTER)) executeInput();
    if (input.keyPressed(GLFW_KEY_BACKSPACE) && !input_.empty()) input_.pop_back();
    if (input.keyPressed(GLFW_KEY_UP) && !history_.empty()) {
        if (historyCursor_ > 0) --historyCursor_;
        input_ = history_[historyCursor_];
    }
    if (input.keyPressed(GLFW_KEY_DOWN) && !history_.empty()) {
        if (historyCursor_ + 1 < history_.size()) input_ = history_[++historyCursor_];
        else { historyCursor_ = history_.size(); input_.clear(); }
    }
    input_ += input.consumeText();
}
