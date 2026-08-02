#define PEEK_COMPILED 1
#include "../peek.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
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

void require(bool condition, std::string_view expression)
{
    if (!condition) {
        std::cerr << "test failure: " << expression << '\n';
        std::exit(1);
    }
}

#define REQUIRE(...) require(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__)

bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

struct point {
    int x, y;
    friend void diagnostic_format(peek::writer& out, const point& value)
    {
        out << "point{" << value.x << ", " << value.y << '}';
    }
};

struct immovable {
    immovable() = default;
    immovable(const immovable&) = delete;
    immovable(immovable&&) = delete;
    friend std::ostream& operator<<(std::ostream& out, const immovable&) { return out << "immovable"; }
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
        int operator*() const { ++owner->dereferences; return owner->values[index]; }
        iterator& operator++() { ++owner->increments; ++index; return *this; }
        iterator operator++(int) { auto copy = *this; ++*this; return copy; }
        friend bool operator==(const iterator&, const iterator&) = default;
    };

    iterator begin() const { return {this, 0}; }
    iterator end() const { return {this, values.size()}; }
    std::vector<int> values;
    mutable int dereferences = 0;
    mutable int increments = 0;
};

int set_errno_and_return(int value) { errno = ERANGE; return value; }

} // namespace

int main()
{
    REQUIRE(peek::format(true) == "true");
    REQUIRE(peek::format(colour::blue) == "2");
    REQUIRE(peek::format('x') == "'x'");
    REQUIRE(peek::format(std::string{}) == "\"\"");
    REQUIRE(peek::format(std::string{"a\nb"}) == "\"a\\nb\"");
    REQUIRE(peek::format(std::pair{3, 5}) == "(3, 5)");
    REQUIRE(peek::format(std::tuple{1, std::string{"two"}}) == "(1, \"two\")");
    REQUIRE(peek::format(std::optional<int>{}) == "nullopt");
    REQUIRE(peek::format(std::optional{7}) == "7");
    REQUIRE(peek::format(std::variant<int, std::string>{std::string{"error"}}) ==
            "variant<1>(\"error\")");
    REQUIRE(peek::format(std::vector{1, 2, 3}) == "[1, 2, 3]");
    REQUIRE(peek::format(std::map<std::string, int>{{"alice", 4}}) == "{\"alice\": 4}");
    REQUIRE(peek::format(point{2, 7}) == "point{2, 7}");
    REQUIRE(peek::format(broken{}) == "<format error>");
    REQUIRE(peek::format(immovable{}) == "immovable");

    char text[] = "not dereferenced as a pointer";
    const auto pointer_text = peek::format(static_cast<char*>(text));
    REQUIRE(pointer_text.starts_with("0x"));
    REQUIRE(!contains(pointer_text, "not dereferenced"));
    REQUIRE(peek::format(nullptr) == "nullptr");

    peek::format_options limits;
    limits.max_items = 2;
    REQUIRE(peek::format(std::vector{0, 1, 2, 3}, limits) == "[0, 1, ... 2 more]");
    counting_range counted{{0, 1, 2, 3}};
    REQUIRE(peek::format(counted, limits) == "[0, 1, ...]");
    REQUIRE(counted.dereferences == 2 && counted.increments == 2);
    limits.max_string = 3;
    REQUIRE(peek::format(std::string{"abcdef"}, limits) == "\"abc...\"");
    limits.max_depth = 1;
    REQUIRE(peek::format(std::vector<std::vector<int>>{{1, 2}}, limits) == "[[...]]");
    limits.max_record = 8;
    REQUIRE(peek::format(std::string(100, 'x'), limits).size() <= 8);

    std::istringstream input{"1 2 3"};
    auto input_range = std::ranges::istream_view<int>(input);
    REQUIRE(peek::format(input_range) == "<unformattable>");
    int first = 0;
    input >> first;
    REQUIRE(first == 1);

    std::string output;
    peek::set_sink([&](std::string_view record) { output.append(record); });
    std::vector<int> order;
    auto mark = [&](int value) { order.push_back(value); return value; };
    PEEK(mark(1), std::pair{mark(2), mark(3)});
    REQUIRE(order == std::vector<int>({1, 2, 3}));
    REQUIRE(contains(output, "mark(1) = 1"));
    REQUIRE(contains(output, "std::pair{mark(2), mark(3)} = (2, 3)"));
    REQUIRE(contains(output, "test.cpp:"));

    output.clear();
    PEEK(std::pair<int, int>{5, 6}, 1 < 2, 3 > 2);
    REQUIRE(contains(output, "std::pair<int, int>{5, 6} = (5, 6)") &&
            contains(output, "1 < 2 = true") && contains(output, "3 > 2 = true"));

    output.clear();
    int conditions = 0;
    PEEK_IF(++conditions == 2, mark(4));
    REQUIRE(conditions == 1 && order.size() == 3 && output.empty());
    PEEK_IF(++conditions == 2, mark(4), immovable{});
    REQUIRE(conditions == 2 && order == std::vector<int>({1, 2, 3, 4}));
    REQUIRE(contains(output, "if(++conditions == 2):"));

    output.clear();
    PEEK(broken{}, 13);
    REQUIRE(contains(output, "broken{} = <format error>, 13 = 13"));

    output.clear();
    errno = EDOM;
    PEEK(set_errno_and_return(9));
    REQUIRE(errno == EDOM);
    bool expression_exception = false;
    errno = EDOM;
    try {
        PEEK([]() -> int { errno = ERANGE; throw std::runtime_error{"user expression"}; }());
    } catch (const std::runtime_error&) {
        expression_exception = true;
    }
    REQUIRE(expression_exception && errno == EDOM);
    peek::set_sink([](std::string_view) { errno = ERANGE; throw std::runtime_error{"sink failure"}; });
    errno = EDOM;
    PEEK(10);
    REQUIRE(errno == EDOM);

    const auto cerr_state = std::tuple{std::cerr.flags(), std::cerr.precision(), std::cerr.fill()};
    PEEK(11);
    REQUIRE(cerr_state == std::tuple{std::cerr.flags(), std::cerr.precision(), std::cerr.fill()});

    output.clear();
    peek::set_sink([&](std::string_view record) { output.append(record); });
    {
        PEEK_SCOPE("outer");
        int state = 42;
        PEEK(state);
        { PEEK_SCOPE(std::string{"inner"}); PEEK(state); }
    }
    REQUIRE(contains(output, "outer  entering"));
    REQUIRE(contains(output, "outer  state = 42"));
    REQUIRE(contains(output, "outer/inner  entering"));
    REQUIRE(contains(output, "outer/inner  finished in "));
    REQUIRE(contains(output, "outer  finished in "));

    int label_calls = 0;
    auto make_label = [&] { ++label_calls; errno = ERANGE; return std::string{"errno-scope"}; };
    errno = EDOM;
    { PEEK_SCOPE(make_label()); }
    REQUIRE(label_calls == 1 && errno == EDOM);

    output.clear();
    try { PEEK_SCOPE("failure"); throw std::runtime_error{"user exception"}; }
    catch (const std::runtime_error&) {}
    REQUIRE(contains(output, "while unwinding"));

    std::atomic<int> active{0}, maximum{0}, records{0};
    std::atomic<bool> complete{true};
    peek::set_sink([&](std::string_view record) {
        const int now = active.fetch_add(1) + 1;
        int seen = maximum.load();
        while (seen < now && !maximum.compare_exchange_weak(seen, now)) {}
        std::this_thread::sleep_for(std::chrono::microseconds{20});
        if (record.empty() || record.back() != '\n' ||
            std::count(record.begin(), record.end(), '\n') != 1) complete = false;
        ++records;
        --active;
    });
    std::vector<std::thread> threads;
    for (int thread = 0; thread < 4; ++thread)
        threads.emplace_back([thread] { for (int item = 0; item < 20; ++item) PEEK(thread, item); });
    for (auto& thread : threads) thread.join();
    REQUIRE(records == 80 && maximum == 1 && complete);

    peek::set_sink({});
    PEEK(12);
    peek::reset_sink();
    REQUIRE(odr_probe() == 1);
}
