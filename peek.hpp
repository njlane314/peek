#ifndef PEEK_PEEK_HPP
#define PEEK_PEEK_HPP

#include <cerrno>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <iomanip>
#include <ios>
#include <mutex>
#include <optional>
#include <ostream>
#include <ranges>
#include <source_location>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace peek {

struct format_options {
    std::size_t max_depth = 5;
    std::size_t max_items = 32;
    std::size_t max_string = 256;
    std::size_t max_record = 4096;
};

namespace detail {

class buffer {
public:
    explicit buffer(std::size_t limit) noexcept : limit_(limit) {}

    void append(std::string_view text) noexcept
    {
        if (text.empty()) {
            return;
        }
        try {
            const auto room = limit_ > text_.size() ? limit_ - text_.size() : 0;
            const auto count = text.size() < room ? text.size() : room;
            text_.append(text.data(), count);
            truncated_ = truncated_ || count != text.size();
        } catch (...) {
            truncated_ = true;
        }
    }

    void push(char value) noexcept
    {
        if (text_.size() >= limit_) {
            truncated_ = true;
            return;
        }
        try {
            text_.push_back(value);
        } catch (...) {
            truncated_ = true;
        }
    }

    [[nodiscard]] std::string_view view() const noexcept { return text_; }

    [[nodiscard]] std::string finish() noexcept
    {
        try {
            if (truncated_ && limit_ >= 3) {
                if (text_.size() < 3) {
                    text_.append(3 - text_.size(), '.');
                } else {
                    text_.replace(text_.size() - 3, 3, "...");
                }
            }
            return std::move(text_);
        } catch (...) {
            return "<format error>";
        }
    }

private:
    std::string text_;
    std::size_t limit_;
    bool truncated_ = false;
};

class limited_streambuf final : public std::streambuf {
public:
    explicit limited_streambuf(buffer& output) noexcept : output_(output) {}

protected:
    std::streamsize xsputn(const char* text, std::streamsize count) override
    {
        if (count > 0) {
            output_.append({text, static_cast<std::size_t>(count)});
        }
        return count;
    }

    int_type overflow(int_type value) override
    {
        if (!traits_type::eq_int_type(value, traits_type::eof())) {
            output_.push(traits_type::to_char_type(value));
        }
        return traits_type::not_eof(value);
    }

private:
    buffer& output_;
};

} // namespace detail

class writer {
public:
    explicit writer(format_options options = {}) noexcept : output_(options.max_record) {}

    writer& operator<<(std::string_view value) noexcept
    {
        output_.append(value);
        return *this;
    }

    writer& operator<<(const std::string& value) noexcept { return *this << std::string_view{value}; }

    template<std::size_t Size>
    writer& operator<<(const char (&value)[Size]) noexcept
    {
        const auto count = Size != 0 && value[Size - 1] == '\0' ? Size - 1 : Size;
        output_.append(std::string_view{value, count});
        return *this;
    }

    writer& operator<<(char value) noexcept
    {
        output_.push(value);
        return *this;
    }

    template<class T>
        requires std::is_pointer_v<std::remove_cvref_t<T>>
    writer& operator<<(T value) noexcept
    {
        if (value == nullptr) {
            output_.append("nullptr");
            return *this;
        }
        try {
            detail::limited_streambuf storage{output_};
            std::ostream out{&storage};
            out << "0x" << std::hex << reinterpret_cast<std::uintptr_t>(value);
        } catch (...) {
            output_.append("<format error>");
        }
        return *this;
    }

    template<class T>
        requires (!std::is_pointer_v<std::remove_cvref_t<T>>) &&
                 requires(std::ostream& out, const T& value) { out << value; }
    writer& operator<<(const T& value) noexcept
    {
        try {
            detail::limited_streambuf storage{output_};
            std::ostream out{&storage};
            out << value;
        } catch (...) {
            output_.append("<format error>");
        }
        return *this;
    }

    [[nodiscard]] std::string_view view() const noexcept { return output_.view(); }

private:
    detail::buffer output_;
};

using sink = std::function<void(std::string_view)>;

namespace detail {

inline void write_stderr(std::string_view record)
{
    static_cast<void>(std::fwrite(record.data(), 1, record.size(), stderr));
    static_cast<void>(std::fflush(stderr));
}

inline sink active_sink = write_stderr;
inline std::recursive_mutex sink_mutex;
inline thread_local bool inside_sink = false;

class errno_guard {
public:
    errno_guard() noexcept : saved_(errno) {}
    errno_guard(const errno_guard&) = delete;
    errno_guard& operator=(const errno_guard&) = delete;
    ~errno_guard() noexcept { errno = saved_; }

private:
    int saved_;
};

template<class Action>
void with_preserved_errno(Action&& action)
{
    errno_guard preserve_errno;
    std::forward<Action>(action)();
}

inline void emit(std::string_view record) noexcept
{
    errno_guard preserve_errno;
    if (inside_sink) {
        return;
    }

    try {
        std::lock_guard lock{sink_mutex};
        sink destination = active_sink;
        if (!destination) {
            return;
        }

        struct recursion_guard {
            recursion_guard() noexcept { inside_sink = true; }
            ~recursion_guard() noexcept { inside_sink = false; }
        } guard;
        destination(record);
    } catch (...) {
    }
}

template<class T>
using plain_t = std::remove_cv_t<std::remove_reference_t<T>>;

template<class T>
inline constexpr bool is_character_v =
    std::same_as<plain_t<T>, char> || std::same_as<plain_t<T>, signed char> ||
    std::same_as<plain_t<T>, unsigned char>;

template<class T>
struct is_string : std::false_type {};

template<class Traits, class Allocator>
struct is_string<std::basic_string<char, Traits, Allocator>> : std::true_type {};

template<class Traits>
struct is_string<std::basic_string_view<char, Traits>> : std::true_type {};

template<class T>
inline constexpr bool is_string_v = is_string<plain_t<T>>::value;

template<class T>
inline constexpr bool is_char_array_v =
    std::is_array_v<std::remove_reference_t<T>> &&
    std::same_as<std::remove_cv_t<std::remove_extent_t<std::remove_reference_t<T>>>, char>;

template<class T>
struct optional_traits {
    static constexpr bool value = false;
};

template<class Value>
struct optional_traits<std::optional<Value>> {
    static constexpr bool value = true;
};

template<class T>
struct variant_traits {
    static constexpr bool value = false;
};

template<class... Values>
struct variant_traits<std::variant<Values...>> {
    static constexpr bool value = true;
};

template<class T, class = void>
struct is_tuple_like : std::false_type {};

template<class T>
struct is_tuple_like<T, std::void_t<decltype(std::tuple_size<plain_t<T>>::value)>> : std::true_type {};

template<class T>
inline constexpr bool is_tuple_like_v = is_tuple_like<T>::value;

template<class T>
concept map_like = std::ranges::forward_range<const plain_t<T>&> && requires {
    typename plain_t<T>::key_type;
    typename plain_t<T>::mapped_type;
};

template<class T>
concept stream_insertable = requires(std::ostream& out, const T& value) { out << value; };

template<class T>
concept adl_formattable = requires(writer& out, const T& value) { diagnostic_format(out, value); };

inline void append_unsigned(buffer& out, std::uintmax_t value) noexcept
{
    char digits[32]{};
    std::size_t size = 0;
    do {
        digits[size++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (size != 0) {
        out.push(digits[--size]);
    }
}

inline void append_escaped(buffer& out, char value, char quote) noexcept
{
    switch (value) {
    case '\\': out.append("\\\\"); break;
    case '\n': out.append("\\n"); break;
    case '\r': out.append("\\r"); break;
    case '\t': out.append("\\t"); break;
    case '\0': out.append("\\0"); break;
    default:
        if (value == quote) {
            out.push('\\');
        }
        if (static_cast<unsigned char>(value) < 0x20U ||
            static_cast<unsigned char>(value) == 0x7fU) {
            constexpr char hex[] = "0123456789abcdef";
            out.append("\\x");
            out.push(hex[(static_cast<unsigned char>(value) >> 4U) & 0x0fU]);
            out.push(hex[static_cast<unsigned char>(value) & 0x0fU]);
        } else {
            out.push(value);
        }
    }
}

inline void append_string(buffer& out, std::string_view value, const format_options& options) noexcept
{
    out.push('"');
    const auto count = value.size() < options.max_string ? value.size() : options.max_string;
    for (std::size_t index = 0; index < count; ++index) {
        append_escaped(out, value[index], '"');
    }
    if (count != value.size()) {
        out.append("...");
    }
    out.push('"');
}

template<class T>
void format_value(buffer& out, const T& value, const format_options& options, std::size_t depth);

template<class Tuple, std::size_t... Index>
void format_tuple(buffer& out,
                  const Tuple& value,
                  const format_options& options,
                  std::size_t depth,
                  std::index_sequence<Index...>)
{
    out.push('(');
    std::size_t position = 0;
    ((position++ == 0 ? void() : out.append(", "),
      format_value(out, std::get<Index>(value), options, depth + 1)),
     ...);
    out.push(')');
}

template<class Range>
void format_range(buffer& out, const Range& value, const format_options& options, std::size_t depth)
{
    out.push('[');
    auto iterator = std::ranges::begin(value);
    const auto end = std::ranges::end(value);
    std::size_t count = 0;
    while (iterator != end && count < options.max_items) {
        if (count != 0) {
            out.append(", ");
        }
        format_value(out, *iterator, options, depth + 1);
        ++iterator;
        ++count;
    }
    if (iterator != end) {
        if (count != 0) {
            out.append(", ");
        }
        out.append("...");
        if constexpr (std::ranges::sized_range<Range>) {
            const auto size = static_cast<std::uintmax_t>(std::ranges::size(value));
            if (size >= count) {
                out.push(' ');
                append_unsigned(out, size - count);
                out.append(" more");
            }
        }
    }
    out.push(']');
}

template<class Range>
void format_map(buffer& out, const Range& value, const format_options& options, std::size_t depth)
{
    out.push('{');
    auto iterator = std::ranges::begin(value);
    const auto end = std::ranges::end(value);
    std::size_t count = 0;
    while (iterator != end && count < options.max_items) {
        if (count != 0) {
            out.append(", ");
        }
        format_value(out, std::get<0>(*iterator), options, depth + 1);
        out.append(": ");
        format_value(out, std::get<1>(*iterator), options, depth + 1);
        ++iterator;
        ++count;
    }
    if (iterator != end) {
        if (count != 0) {
            out.append(", ");
        }
        out.append("...");
        if constexpr (std::ranges::sized_range<Range>) {
            const auto size = static_cast<std::uintmax_t>(std::ranges::size(value));
            if (size >= count) {
                out.push(' ');
                append_unsigned(out, size - count);
                out.append(" more");
            }
        }
    }
    out.push('}');
}

template<class T>
void format_value(buffer& out, const T& value, const format_options& options, std::size_t depth)
{
    using value_type = plain_t<T>;

    if constexpr (adl_formattable<T>) {
        writer custom{options};
        diagnostic_format(custom, value);
        out.append(custom.view());
    } else if constexpr (is_string_v<T>) {
        append_string(out, std::string_view{value}, options);
    } else if constexpr (is_char_array_v<T>) {
        constexpr auto extent = std::extent_v<std::remove_reference_t<T>>;
        const auto size = extent != 0 && value[extent - 1] == '\0' ? extent - 1 : extent;
        append_string(out, std::string_view{value, size}, options);
    } else if constexpr (is_character_v<T>) {
        out.push('\'');
        append_escaped(out, static_cast<char>(value), '\'');
        out.push('\'');
    } else if constexpr (std::same_as<value_type, bool>) {
        out.append(value ? "true" : "false");
    } else if constexpr (std::integral<value_type> || std::floating_point<value_type>) {
        limited_streambuf storage{out};
        std::ostream stream{&storage};
        stream << value;
    } else if constexpr (std::is_enum_v<value_type>) {
        format_value(out, static_cast<std::underlying_type_t<value_type>>(value), options, depth);
    } else if constexpr (std::same_as<value_type, std::nullptr_t>) {
        out.append("nullptr");
    } else if constexpr (std::is_pointer_v<value_type>) {
        if (value == nullptr) {
            out.append("nullptr");
        } else {
            limited_streambuf storage{out};
            std::ostream stream{&storage};
            stream << "0x" << std::hex << reinterpret_cast<std::uintptr_t>(value);
        }
    } else if constexpr (optional_traits<value_type>::value) {
        if (!value) {
            out.append("nullopt");
        } else if (depth >= options.max_depth) {
            out.append("...");
        } else {
            format_value(out, *value, options, depth + 1);
        }
    } else if constexpr (variant_traits<value_type>::value) {
        if (value.valueless_by_exception()) {
            out.append("variant<valueless>");
        } else if (depth >= options.max_depth) {
            out.append("variant<...>");
        } else {
            out.append("variant<");
            append_unsigned(out, value.index());
            out.append(">(");
            std::visit([&](const auto& item) { format_value(out, item, options, depth + 1); }, value);
            out.push(')');
        }
    } else if constexpr (is_tuple_like_v<T>) {
        if (depth >= options.max_depth) {
            out.append("(...)");
        } else {
            format_tuple(out,
                         value,
                         options,
                         depth,
                         std::make_index_sequence<std::tuple_size_v<value_type>>{});
        }
    } else if constexpr (map_like<T>) {
        if (depth >= options.max_depth) {
            out.append("{...}");
        } else {
            format_map(out, value, options, depth);
        }
    } else if constexpr (std::ranges::forward_range<const value_type&>) {
        if (depth >= options.max_depth) {
            out.append("[...]");
        } else {
            format_range(out, value, options, depth);
        }
    } else if constexpr (stream_insertable<T>) {
        limited_streambuf storage{out};
        std::ostream stream{&storage};
        stream << value;
    } else {
        out.append("<unformattable>");
    }
}

template<class T>
std::string safe_format(const T& value, format_options options = {}) noexcept
{
    errno_guard preserve_errno;
    try {
        buffer output{options.max_record};
        format_value(output, value, options, 0);
        return output.finish();
    } catch (...) {
        return "<format error>";
    }
}

inline std::string_view trim(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

inline bool plausible_template(std::string_view text, std::size_t opening) noexcept
{
    std::size_t nested = 1;
    char quote = 0;
    bool escaped = false;
    for (std::size_t index = opening + 1; index < text.size(); ++index) {
        const char value = text[index];
        if (quote != 0) {
            if (escaped) {
                escaped = false;
            } else if (value == '\\') {
                escaped = true;
            } else if (value == quote) {
                quote = 0;
            }
        } else if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == '<') {
            ++nested;
        } else if (value == '>' && --nested == 0) {
            std::size_t following = index + 1;
            while (following < text.size() &&
                   (text[following] == ' ' || text[following] == '\t' ||
                    text[following] == '\n')) {
                ++following;
            }
            if (following == text.size()) {
                return true;
            }
            const char next = text[following];
            const bool operand = (next >= 'a' && next <= 'z') ||
                                 (next >= 'A' && next <= 'Z') ||
                                 (next >= '0' && next <= '9') || next == '_' ||
                                 next == '\'' || next == '"' || next == '=';
            return !operand;
        }
    }
    return false;
}

inline std::vector<std::string_view> split_names(std::string_view text,
                                                  std::size_t expected,
                                                  bool angles = true)
{
    std::vector<std::string_view> names;
    names.reserve(expected);
    if (expected == 0) {
        return names;
    }
    if (expected == 1) {
        names.push_back(trim(text));
        return names;
    }

    std::size_t start = 0;
    std::size_t round = 0;
    std::size_t square = 0;
    std::size_t brace = 0;
    std::size_t angle = 0;
    char quote = 0;
    bool escaped = false;
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char value = text[index];
        if (quote != 0) {
            if (escaped) {
                escaped = false;
            } else if (value == '\\') {
                escaped = true;
            } else if (value == quote) {
                quote = 0;
            }
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == '(') {
            ++round;
        } else if (value == ')' && round != 0) {
            --round;
        } else if (value == '[') {
            ++square;
        } else if (value == ']' && square != 0) {
            --square;
        } else if (value == '{') {
            ++brace;
        } else if (value == '}' && brace != 0) {
            --brace;
        } else if (angles && value == '<' && plausible_template(text, index)) {
            ++angle;
        } else if (angles && value == '>' && angle != 0) {
            --angle;
        } else if (value == ',' && round == 0 && square == 0 && brace == 0 && angle == 0) {
            names.push_back(trim(text.substr(start, index - start)));
            start = index + 1;
        }
    }
    names.push_back(trim(text.substr(start)));
    if (names.size() != expected && angles) {
        return split_names(text, expected, false);
    }
    if (names.size() != expected) {
        names.clear();
        names.resize(expected, "value");
    }
    return names;
}

struct field {
    std::string name;
    std::string value;
};

class capture_pack {
public:
    template<class... Values>
    capture_pack(std::string_view expressions, Values&&... values) noexcept
    {
        try {
            const auto names = split_names(expressions, sizeof...(Values));
            fields_.reserve(sizeof...(Values));
            std::size_t index = 0;
            auto capture = [&](const auto& value) noexcept {
                const auto name = names[index++];
                try {
                    fields_.push_back(field{std::string{name}, safe_format(value, format_options{})});
                } catch (...) {
                }
            };
            (capture(values), ...);
        } catch (...) {
            fields_.clear();
        }
    }

    [[nodiscard]] const std::vector<field>& fields() const noexcept { return fields_; }

private:
    std::vector<field> fields_;
};

inline std::string_view basename(std::string_view path) noexcept
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

inline std::vector<std::string>& scope_stack()
{
    thread_local std::vector<std::string> stack;
    return stack;
}

inline void append_prefix(buffer& out, const std::source_location& location) noexcept
{
    out.append(basename(location.file_name()));
    out.push(':');
    append_unsigned(out, location.line());
    out.append("  ");
}

inline void append_scope_path(buffer& out) noexcept
{
    try {
        const auto& stack = scope_stack();
        for (std::size_t index = 0; index < stack.size(); ++index) {
            if (index != 0) {
                out.push('/');
            }
            out.append(stack[index]);
        }
        if (!stack.empty()) {
            out.append("  ");
        }
    } catch (...) {
    }
}

inline void emit_dump(const std::source_location& location,
                      std::string_view condition,
                      const capture_pack& values) noexcept
{
    errno_guard preserve_errno;
    try {
        const format_options options;
        buffer output{options.max_record > 0 ? options.max_record - 1 : 0};
        append_prefix(output, location);
        append_scope_path(output);
        if (!condition.empty()) {
            output.append("if(");
            output.append(trim(condition));
            output.append("): ");
        }
        const auto& fields = values.fields();
        if (fields.empty()) {
            output.append("<no values>");
        }
        for (std::size_t index = 0; index < fields.size(); ++index) {
            if (index != 0) {
                output.append(", ");
            }
            output.append(fields[index].name);
            output.append(" = ");
            output.append(fields[index].value);
        }
        auto record = output.finish();
        record.push_back('\n');
        emit(record);
    } catch (...) {
    }
}

template<class Name>
std::string scope_label(const Name& name) noexcept
{
    errno_guard preserve_errno;
    try {
        buffer output{format_options{}.max_string};
        if constexpr (is_string_v<Name>) {
            output.append(std::string_view{name});
        } else if constexpr (is_char_array_v<Name>) {
            constexpr auto extent = std::extent_v<std::remove_reference_t<Name>>;
            const auto size = extent != 0 && name[extent - 1] == '\0' ? extent - 1 : extent;
            output.append(std::string_view{name, size});
        } else {
            output.append(safe_format(name));
        }
        return output.finish();
    } catch (...) {
        return "<scope>";
    }
}

inline void emit_scope(const std::source_location& location,
                       std::string_view action,
                       std::optional<double> elapsed_ms = std::nullopt,
                       bool unwinding = false) noexcept
{
    errno_guard preserve_errno;
    try {
        const format_options options;
        buffer output{options.max_record > 0 ? options.max_record - 1 : 0};
        append_prefix(output, location);
        append_scope_path(output);
        output.append(action);
        if (elapsed_ms) {
            output.append(" in ");
            limited_streambuf storage{output};
            std::ostream stream{&storage};
            stream << std::fixed << std::setprecision(2) << *elapsed_ms << " ms";
        }
        if (unwinding) {
            output.append(" while unwinding");
        }
        auto record = output.finish();
        record.push_back('\n');
        emit(record);
    } catch (...) {
    }
}

} // namespace detail

inline void set_sink(sink destination) noexcept
{
    detail::errno_guard preserve_errno;
    try {
        std::lock_guard lock{detail::sink_mutex};
        detail::active_sink = std::move(destination);
    } catch (...) {
    }
}

inline void reset_sink() noexcept
{
    set_sink(detail::write_stderr);
}

template<class T>
[[nodiscard]] std::string format(const T& value, format_options options = {}) noexcept
{
    return detail::safe_format(value, options);
}

class scope {
public:
    template<class Name>
    scope(detail::errno_guard&&,
          std::source_location location,
          Name&& name) noexcept
        : location_(location), started_(std::chrono::steady_clock::now()),
          uncaught_(std::uncaught_exceptions())
    {
        detail::errno_guard preserve_errno;
        try {
            label_ = detail::scope_label(name);
            detail::scope_stack().push_back(label_);
            active_ = true;
            detail::emit_scope(location_, "entering");
        } catch (...) {
            active_ = false;
        }
    }

    scope(const scope&) = delete;
    scope& operator=(const scope&) = delete;
    scope(scope&&) = delete;
    scope& operator=(scope&&) = delete;

    ~scope() noexcept
    {
        detail::errno_guard preserve_errno;
        if (!active_) {
            return;
        }
        try {
            const auto elapsed = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started_).count();
            detail::emit_scope(location_, "finished", elapsed,
                               std::uncaught_exceptions() > uncaught_);
            detail::scope_stack().pop_back();
        } catch (...) {
            try {
                detail::scope_stack().pop_back();
            } catch (...) {
            }
        }
    }

private:
    std::source_location location_;
    std::chrono::steady_clock::time_point started_;
    int uncaught_;
    std::string label_;
    bool active_ = false;
};

} // namespace peek

#ifndef PEEK_COMPILED
#define PEEK_COMPILED 0
#endif

#if PEEK_COMPILED

#define PEEK_DETAIL_JOIN_INNER(left, right) left##right
#define PEEK_DETAIL_JOIN(left, right) PEEK_DETAIL_JOIN_INNER(left, right)

#define PEEK(...)                                                                    \
    do {                                                                             \
        ::peek::detail::with_preserved_errno([&] {                                   \
            ::peek::detail::emit_dump(                                               \
                std::source_location::current(),                                     \
                {},                                                                  \
                ::peek::detail::capture_pack{std::string_view{#__VA_ARGS__}          \
                                                 __VA_OPT__(, ) __VA_ARGS__});        \
        });                                                                          \
    } while (false)

#define PEEK_IF(condition, ...)                                                       \
    do {                                                                             \
        ::peek::detail::with_preserved_errno([&] {                                   \
            if (static_cast<bool>(condition)) {                                      \
                ::peek::detail::emit_dump(                                           \
                    std::source_location::current(),                                 \
                    std::string_view{#condition},                                    \
                    ::peek::detail::capture_pack{std::string_view{#__VA_ARGS__}      \
                                                     __VA_OPT__(, ) __VA_ARGS__});    \
            }                                                                        \
        });                                                                          \
    } while (false)

#define PEEK_SCOPE(name)                                                             \
    [[maybe_unused]] ::peek::scope PEEK_DETAIL_JOIN(peek_scope_, __LINE__){          \
        ::peek::detail::errno_guard{}, std::source_location::current(), (name)}

#else

#define PEEK(...) do {} while (false)
#define PEEK_IF(...) do {} while (false)
#define PEEK_SCOPE(...) do {} while (false)

#endif

#endif
