// SPDX-FileCopyrightText: 2025-2027 Robin Lindén <dev@robinlinden.eu>
//
// SPDX-License-Identifier: BSD-2-Clause

#ifndef STARLARK_TOKENIZER_H_
#define STARLARK_TOKENIZER_H_

#include "starlark/token.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace starlark {

class Tokenizer {
public:
    explicit Tokenizer(std::string_view input) : input_(input) {}

    std::optional<Token> tokenize() {
        if (!pending_tokens_.empty()) {
            auto token = pending_tokens_.back();
            pending_tokens_.pop_back();
            return token;
        }

        // If we are starting a new line and find a non-whitespace/comment
        // character, we check for an indentation change.
        while (std::exchange(at_line_start_, false)) {
            std::size_t current_indent = 0;
            while (pos_ < input_.size() && input_[pos_] == ' ') {
                ++current_indent;
                ++pos_;
            }

            if (pos_ < input_.size() && input_[pos_] == '#') {
                while (pos_ < input_.size() && input_[pos_] != '\n') {
                    ++pos_;
                }

                ++pos_;
                at_line_start_ = true;
            } else if (pos_ < input_.size() && input_[pos_] != '\n') {
                handle_indent_change(current_indent);

                if (!pending_tokens_.empty()) {
                    auto token = pending_tokens_.back();
                    pending_tokens_.pop_back();
                    return token;
                }
            }
        }

        skip_comments_and_whitespace();

        // At EOF, emit dedents for all remaining indentation levels.
        if (pos_ >= input_.size()) {
            if (indent_stack_.size() > 1) {
                indent_stack_.pop_back();
                return token::Dedent{};
            }

            return token::Eof{};
        }

        if (input_[pos_] == '\n') {
            ++pos_;
            at_line_start_ = true;
            return token::Newline{};
        }

        if (auto next = input_.substr(pos_, 3); next == R"(""")" || next == R"(''')") {
            return tokenize_string<StringMode::Normal>(next);
        }

        if (auto next = input_.substr(pos_, 1); next == "\"" || next == "'") {
            return tokenize_string<StringMode::Normal>(next);
        }

        // TODO(robinlinden): raw byte literals && byte literals.
        if (auto next = input_.substr(pos_, 2); next == "r'" || next == R"(r")") {
            ++pos_;
            return tokenize_string<StringMode::Raw>(next.substr(1));
        }

        if (is_alpha(input_[pos_])) {
            return tokenize_identifier();
        }

        static constexpr auto kCanStartFloat = [](std::string_view next) {
            return next.size() >= 2 && next[0] == '.' && is_digit(next[1]);
        };
        static constexpr auto kCanStartNegativeNumber = [](std::string_view next) {
            return next.size() >= 2 && next[0] == '-' &&
                   (is_digit(next[1]) || kCanStartFloat(next.substr(1, 2)));
        };

        if (is_digit(input_[pos_]) || kCanStartFloat(input_.substr(pos_, 2)) ||
            kCanStartNegativeNumber(input_.substr(pos_, 3))) {
            return tokenize_number();
        }

        return tokenize_punctuator();
    }

private:
    bool is_whitespace(char c) const { return c == ' ' || c == '\t' || c == '\r'; }

    bool is_alpha(char c) const {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    }

    static bool is_digit(char c) { return c >= '0' && c <= '9'; }

    void skip_comments_and_whitespace() {
        bool continue_skipping = true;
        while (std::exchange(continue_skipping, false)) {
            while (pos_ < input_.size() && is_whitespace(input_[pos_])) {
                ++pos_;
            }

            if (pos_ < input_.size() && input_[pos_] == '#') {
                continue_skipping = true;
                while (pos_ < input_.size() && input_[pos_] != '\n') {
                    ++pos_;
                }
            }
        }
    }

    void handle_indent_change(std::size_t current_indent) {
        assert(!indent_stack_.empty());
        std::size_t previous_indent = indent_stack_.back();

        if (current_indent > previous_indent) {
            indent_stack_.push_back(current_indent);
            pending_tokens_.push_back(token::Indent{});
        } else if (current_indent < previous_indent) {
            while (!indent_stack_.empty() && indent_stack_.back() > current_indent) {
                indent_stack_.pop_back();
                pending_tokens_.push_back(token::Dedent{});
            }
        }
    }

    std::optional<Token> tokenize_number() {
        assert(is_digit(input_[pos_]) || input_[pos_] == '.' || input_[pos_] == '-');

        std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
        }

        while (pos_ < input_.size() && is_digit(input_[pos_])) {
            ++pos_;
        }

        bool is_float = false;
        if (pos_ < input_.size() && input_[pos_] == '.') {
            is_float = true;
            ++pos_;
            while (pos_ < input_.size() && is_digit(input_[pos_])) {
                ++pos_;
            }
        }

        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }

            bool has_exponent_digits{false};
            while (pos_ < input_.size() && is_digit(input_[pos_])) {
                has_exponent_digits = true;
                ++pos_;
            }

            if (!has_exponent_digits) {
                return std::nullopt;
            }
        }

        if (pos_ < input_.size() && (is_alpha(input_[pos_]) || input_[pos_] == '.')) {
            return std::nullopt;
        }

        auto numstr = input_.substr(start, pos_ - start);

        if (is_float) {
            double value{};
            auto [ptr, ec] = std::from_chars(numstr.data(), numstr.data() + numstr.size(), value);
            if (ec != std::errc{} || ptr != numstr.data() + numstr.size()) {
                return std::nullopt;
            }

            return token::FloatLiteral{value};
        }

        std::int64_t value{};
        auto [ptr, ec] = std::from_chars(numstr.data(), numstr.data() + numstr.size(), value);
        if (ec != std::errc{} || ptr != numstr.data() + numstr.size()) {
            return std::nullopt;
        }

        return token::IntLiteral{value};
    }

    enum class StringMode : std::uint8_t {
        Normal,
        Raw,
    };

    template<StringMode ModeT>
    std::optional<Token> tokenize_string(std::string_view end_marker) {
        assert(
            std::ranges::all_of(end_marker, [](char c) { return c == '\''; }) ||
            std::ranges::all_of(end_marker, [](char c) { return c == '"'; }));
        assert(input_.substr(pos_, end_marker.size()) == end_marker);
        pos_ += end_marker.size(); // Skip the opening quotes.

        std::string value;
        while (pos_ < input_.size()) {
            if (input_.substr(pos_, end_marker.size()) == end_marker) {
                pos_ += end_marker.size(); // Skip the closing quotes.
                return token::StringLiteral{std::move(value)};
            }

            char c = input_[pos_++];
            if constexpr (ModeT == StringMode::Raw) {
                value.push_back(c);
            } else if (c != '\\') {
                value.push_back(c);
            } else {
                if (pos_ >= input_.size()) {
                    return std::nullopt;
                }

                // TODO(robinlinden): More escapes.
                switch (input_[pos_++]) {
                case 'a':
                    value.push_back('\a');
                    break;
                case 'b':
                    value.push_back('\b');
                    break;
                case 'f':
                    value.push_back('\f');
                    break;
                case 'n':
                    value.push_back('\n');
                    break;
                case 'r':
                    value.push_back('\r');
                    break;
                case 't':
                    value.push_back('\t');
                    break;
                case 'v':
                    value.push_back('\v');
                    break;
                case '\\':
                    value.push_back('\\');
                    break;
                default:
                    return std::nullopt;
                }
            }
        }

        return std::nullopt;
    }

    std::optional<Token> tokenize_identifier() {
        assert(is_alpha(input_[pos_]) || input_[pos_] == '_');

        std::size_t start = pos_;
        while (pos_ < input_.size() && (is_alpha(input_[pos_]) || is_digit(input_[pos_]))) {
            ++pos_;
        }

        auto name = input_.substr(start, pos_ - start);
        if (name == "and")
            return token::And{};
        if (name == "else")
            return token::Else{};
        if (name == "load")
            return token::Load{};
        if (name == "break")
            return token::Break{};
        if (name == "for")
            return token::For{};
        if (name == "not")
            return token::Not{};
        if (name == "continue")
            return token::Continue{};
        if (name == "if")
            return token::If{};
        if (name == "or")
            return token::Or{};
        if (name == "def")
            return token::Def{};
        if (name == "in")
            return token::In{};
        if (name == "pass")
            return token::Pass{};
        if (name == "elif")
            return token::Elif{};
        if (name == "lambda")
            return token::Lambda{};
        if (name == "return")
            return token::Return{};

        static constexpr auto kReserved = std::to_array<std::string_view>({
            "as",
            "global",
            "assert",
            "import",
            "async",
            "is",
            "await",
            "nonlocal",
            "class",
            "raise",
            "del",
            "try",
            "except",
            "while",
            "finally",
            "with",
            "from",
            "yield",
        });

        // TODO(robinlinden): Return nice error codes.
        if (std::ranges::contains(kReserved, name)) {
            return std::nullopt;
        }

        return token::Identifier{std::string{name}};
    }

    std::optional<Token> tokenize_punctuator() {
        static auto const puncts = [] {
            auto punctuators = std::to_array<std::pair<std::string_view, Token>>({
                {"+", token::Plus{}},
                {"-", token::Minus{}},
                {"*", token::Star{}},
                {"/", token::Slash{}},
                {"//", token::DoubleSlash{}},
                {"%", token::Percent{}},
                {"**", token::DoubleStar{}},
                {"&", token::Ampersand{}},
                {"|", token::Pipe{}},
                {"^", token::Caret{}},
                {"<<", token::LShift{}},
                {">>", token::RShift{}},
                {".", token::Dot{}},
                {",", token::Comma{}},
                {"=", token::Equals{}},
                {";", token::Semicolon{}},
                {":", token::Colon{}},
                {"(", token::LParen{}},
                {")", token::RParen{}},
                {"[", token::LBracket{}},
                {"]", token::RBracket{}},
                {"{", token::LBrace{}},
                {"}", token::RBrace{}},
                {"<", token::Less{}},
                {">", token::Greater{}},
                {"==", token::EqualEqual{}},
                {"!=", token::NotEqual{}},
                {"+=", token::PlusEquals{}},
                {"-=", token::MinusEquals{}},
                {"*=", token::StarEquals{}},
                {"/=", token::SlashEquals{}},
                {"%=", token::PercentEquals{}},
                {"~", token::Tilde{}},
                {"&=", token::AmpersandEquals{}},
                {"|=", token::PipeEquals{}},
                {"^=", token::CaretEquals{}},
                {"<=", token::LessOrEqual{}},
                {"<<=", token::LShiftEquals{}},
                {">=", token::GreaterOrEqual{}},
                {">>=", token::RShiftEquals{}},
            });

            // Sort by length descending to ensure longer punctuators are
            // matched first.
            std::ranges::sort(
                punctuators,
                [](auto const a, auto const b) { return a.size() > b.size(); },
                &decltype(punctuators)::value_type::first);

            return punctuators;
        }();

        for (auto const &[str, punctuator] : puncts) {
            if (input_.substr(pos_, str.size()) == str) {
                pos_ += str.size();
                return punctuator;
            }
        }

        return std::nullopt;
    }

    std::string_view input_;
    std::size_t pos_ = 0;
    std::vector<std::size_t> indent_stack_{0};
    std::vector<Token> pending_tokens_;
    bool at_line_start_{true};
};

inline std::optional<std::vector<Token>> tokenize(std::string_view input) {
    Tokenizer tokenizer{input};
    std::vector<Token> tokens;

    while (true) {
        auto token = tokenizer.tokenize();
        if (!token) {
            return std::nullopt;
        }

        if (std::holds_alternative<token::Eof>(*token)) {
            break;
        }

        tokens.push_back(std::move(*token));
    }

    return tokens;
}

} // namespace starlark

#endif // STARLARK_TOKENIZER_H_
