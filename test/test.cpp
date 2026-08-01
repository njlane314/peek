#define PEEK_COMPILED 1
#include "../peek.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <forward_list>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

int odr_probe();

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "test failure: " << message << '\n';
        std::exit(1);
    }
}

bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

struct point {
    int x;
    int y;

    friend void diagnostic_format(peek::writer& out, const point& value)
    {
        out << "point{" << value.x << ", " << value.y << '}';
    }
};

struct immovable {
    immovable() = default;
    immovable(const immovable&) = delete;
    immovable(immovable&&) = delete;

    friend std::ostream& operator<<(std::ostream& out, const immovable&)
    {
        return out << "immovable";
    }
};

struct broken {
    friend void diagnostic_format(peek::writer&, const broken&)
    {
        throw std::runtime_error{"broken formatter"};
    }
};

enum class colour { blue = 2 };

struct counting_range {
    struct iterator {
        using value_type = int;
        using difference_type = std::ptrdiff_t;
        using iterator_concept = std::forward_iterator_tag;

        const counting_range* owner{};
        std::size_t index{};

        int operator*() const
        {
            ++owner->dereferences;
            return owner->values[index];
        }

        iterator& operator++()
        {
            ++owner->increments;
            ++index;
            return *this;
        }

        iterator operator++(int)
        {
            auto copy = *this;
            ++*this;
            return copy;
        }

        friend bool operator==(const iterator&, const iterator&) = default;
    };

    iterator begin() const { return {this, 0}; }
    iterator end() const { return {this, values.size()}; }

    std::vector<int> values;
    mutable int dereferences = 0;
    mutable int increments = 0;
};

int set_errno_and_return(int value)
{
    errno = ERANGE;
    return value;
}

} // namespace

int main()
{
    require(peek::format(true) == "true", "bool formatting");
    require(peek::format(colour::blue) == "2", "enum formatting");
    require(peek::format('x') == "'x'", "character formatting");
    require(peek::format(std::string{}) == "\"\"", "empty string formatting");
    require(peek::format(std::string{"a\nb"}) == "\"a\\nb\"", "string escaping");
    require(peek::format(std::pair{3, 5}) == "(3, 5)", "pair formatting");
    require(peek::format(std::tuple{1, std::string{"two"}}) == "(1, \"two\")",
            "tuple formatting");
    require(peek::format(std::optional<int>{}) == "nullopt", "optional formatting");
    require(peek::format(std::optional{7}) == "7", "engaged optional formatting");
    require(peek::format(std::variant<int, std::string>{std::string{"error"}}) ==
                "variant<1>(\"error\")",
            "variant formatting");
    require(peek::format(std::vector{1, 2, 3}) == "[1, 2, 3]", "range formatting");
    require(peek::format(std::map<std::string, int>{{"alice", 4}}) == "{\"alice\": 4}",
            "map formatting");
    require(peek::format(point{2, 7}) == "point{2, 7}", "ADL formatting");
    require(peek::format(broken{}) == "<format error>", "formatter failure containment");
    require(peek::format(immovable{}) == "immovable", "noncopyable formatting");

    char text[] = "not dereferenced as a pointer";
    char* pointer = text;
    const auto pointer_text = peek::format(pointer);
    require(pointer_text.starts_with("0x"), "pointers render as addresses");
    require(!contains(pointer_text, "not dereferenced"), "pointers are not dereferenced");
    require(peek::format(nullptr) == "nullptr", "null pointer formatting");

    peek::format_options limits;
    limits.max_items = 2;
    require(peek::format(std::vector{0, 1, 2, 3}, limits) == "[0, 1, ... 2 more]",
            "sized ranges are bounded");
    counting_range counted{{0, 1, 2, 3}};
    require(peek::format(counted, limits) == "[0, 1, ...]", "unsized ranges are bounded");
    require(counted.dereferences == 2 && counted.increments == 2,
            "bounded rendering does not traverse a range remainder");
    limits.max_string = 3;
    require(peek::format(std::string{"abcdef"}, limits) == "\"abc...\"",
            "strings are bounded");
    limits.max_depth = 1;
    require(peek::format(std::vector<std::vector<int>>{{1, 2}}, limits) == "[[...]]",
            "recursive formatting is bounded");
    limits.max_record = 8;
    require(peek::format(std::string(100, 'x'), limits).size() <= 8,
            "records are bounded while being written");

    std::istringstream input{"1 2 3"};
    auto input_range = std::ranges::istream_view<int>(input);
    require(peek::format(input_range) == "<unformattable>", "input ranges are not rendered");
    int first = 0;
    input >> first;
    require(first == 1, "formatting does not consume an input range");

    std::string output;
    peek::set_sink([&](std::string_view record) { output.append(record); });

    std::vector<int> order;
    auto mark = [&](int value) {
        order.push_back(value);
        return value;
    };
    PEEK(mark(1), std::pair{mark(2), mark(3)});
    require(order == std::vector<int>({1, 2, 3}), "expressions evaluate once, left-to-right");
    require(contains(output, "mark(1) = 1"), "first expression name");
    require(contains(output, "std::pair{mark(2), mark(3)} = (2, 3)"),
            "brace-containing expression name");
    require(contains(output, "test.cpp:"), "source location is the call site");

    output.clear();
    PEEK(std::pair<int, int>{5, 6}, 1 < 2, 3 > 2);
    require(contains(output, "std::pair<int, int>{5, 6} = (5, 6)") &&
                contains(output, "1 < 2 = true") && contains(output, "3 > 2 = true"),
            "template commas and comparison operators keep their expression names");

    output.clear();
    int conditions = 0;
    PEEK_IF(++conditions == 2, mark(4));
    require(conditions == 1 && order.size() == 3 && output.empty(),
            "false PEEK_IF evaluates only its condition");
    PEEK_IF(++conditions == 2, mark(4), immovable{});
    require(conditions == 2 && order == std::vector<int>({1, 2, 3, 4}),
            "true PEEK_IF evaluates each expression once");
    require(contains(output, "if(++conditions == 2):"), "conditional expression is shown");

    output.clear();
    PEEK(broken{}, 13);
    require(contains(output, "broken{} = <format error>, 13 = 13"),
            "one formatter failure does not hide later fields");

    output.clear();
    errno = EDOM;
    PEEK(set_errno_and_return(9));
    require(errno == EDOM, "PEEK preserves errno around expressions and formatting");
    bool expression_exception = false;
    errno = EDOM;
    try {
        PEEK([]() -> int {
            errno = ERANGE;
            throw std::runtime_error{"user expression"};
        }());
    } catch (const std::runtime_error&) {
        expression_exception = true;
    }
    require(expression_exception && errno == EDOM,
            "user expression exceptions propagate while errno is restored");
    peek::set_sink([](std::string_view) {
        errno = ERANGE;
        throw std::runtime_error{"sink failure"};
    });
    errno = EDOM;
    PEEK(10);
    require(errno == EDOM, "sink failure is contained and errno is preserved");

    const auto flags = std::cerr.flags();
    const auto precision = std::cerr.precision();
    const auto fill = std::cerr.fill();
    PEEK(11);
    require(std::cerr.flags() == flags && std::cerr.precision() == precision &&
                std::cerr.fill() == fill,
            "diagnostics do not alter cerr formatting");

    output.clear();
    peek::set_sink([&](std::string_view record) { output.append(record); });
    {
        PEEK_SCOPE("outer");
        int state = 42;
        PEEK(state);
        {
            PEEK_SCOPE(std::string{"inner"});
            PEEK(state);
        }
    }
    require(contains(output, "outer  entering"), "scope entry");
    require(contains(output, "outer  state = 42"), "scope context on values");
    require(contains(output, "outer/inner  entering"), "nested scope path");
    require(contains(output, "outer/inner  finished in "), "nested scope timing");
    require(contains(output, "outer  finished in "), "outer scope timing");

    int label_calls = 0;
    auto make_label = [&] {
        ++label_calls;
        errno = ERANGE;
        return std::string{"errno-scope"};
    };
    errno = EDOM;
    {
        PEEK_SCOPE(make_label());
    }
    require(label_calls == 1 && errno == EDOM,
            "scope labels evaluate once and the macro preserves errno");

    output.clear();
    try {
        PEEK_SCOPE("failure");
        throw std::runtime_error{"user exception"};
    } catch (const std::runtime_error&) {
    }
    require(contains(output, "while unwinding"), "scope reports exception unwinding");

    std::atomic<int> active{0};
    std::atomic<int> maximum{0};
    std::atomic<int> records{0};
    std::atomic<bool> complete{true};
    peek::set_sink([&](std::string_view record) {
        const int now = active.fetch_add(1) + 1;
        int seen = maximum.load();
        while (seen < now && !maximum.compare_exchange_weak(seen, now)) {
        }
        std::this_thread::sleep_for(std::chrono::microseconds{20});
        if (record.empty() || record.back() != '\n' ||
            std::count(record.begin(), record.end(), '\n') != 1) {
            complete = false;
        }
        ++records;
        --active;
    });
    std::vector<std::thread> threads;
    for (int thread = 0; thread < 4; ++thread) {
        threads.emplace_back([thread] {
            for (int item = 0; item < 20; ++item) {
                PEEK(thread, item);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    require(records == 80 && maximum == 1 && complete,
            "records are complete and serialized between threads");

    peek::set_sink({});
    PEEK(12);
    peek::reset_sink();
    require(odr_probe() == 1, "header has one-definition-rule-safe state");
}
