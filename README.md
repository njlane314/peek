# peek

`peek` is a small C++20 developer-diagnostics library for answering one
question: what is the program doing here, with these values, and how did it get
here?

```cpp
#define PEEK_COMPILED 1
#include <peek.hpp>

PEEK(x, answer, graph[u]);
PEEK_IF(distance[v] < 0, v, distance[v]);

{
    PEEK_SCOPE("dijkstra");
    run_dijkstra();
}
```

Typical output is intentionally compact:

```text
main.cpp:8  x = 7, answer = 42, graph[u] = [1, 4, 9]
main.cpp:9  if(distance[v] < 0): v = 8, distance[v] = -1
main.cpp:12  dijkstra  finished in 2.41 ms
```

Diagnostics are removed by default. Define `PEEK_COMPILED` to `1` before the
header to enable them; the policy is deliberately independent of `LOCAL`,
`NDEBUG`, and `ONLINE_JUDGE`. Disabled arguments are not evaluated and do not
need to be valid C++. With `PEEK_COMPILED=0`, the header exposes only the three
no-op macros and includes no standard-library machinery.

Enabled arguments are evaluated exactly once, from left to right. Values should
still not carry important side effects. Output is bounded, synchronous, and
serialized between threads. Formatting covers strings, scalars, pointers
(addresses only), optionals, variants, tuples, maps, and forward ranges. Add an
ADL customization for a user type when needed:

As with other function-like macros, parenthesize a `PEEK_IF` condition that
contains a comma, and place separate `PEEK_SCOPE` declarations on separate
source lines.

```cpp
void diagnostic_format(peek::writer& out, point const& value)
{
    out << "point{" << value.x << ", " << value.y << '}';
}
```

`peek::format(value)` uses the same formatter. `peek::set_sink(callable)` changes
the synchronous destination; the callable receives one complete record. An
empty sink discards output, and `peek::reset_sink()` restores standard error.
Sink and formatter failures do not escape diagnostic code. Default bounds are
five levels, 32 range items, 256 string bytes, and 4096 bytes per record;
`peek::format_options` can tighten them for direct formatting.

In a [`cfx`](https://github.com/njlane314/cfx) solution archive, install the
repository directly as a submodule:

```sh
git submodule add https://github.com/njlane314/peek include/peek
```

`cfx` makes that root available as `<peek.hpp>`, enables diagnostics for local
builds, and disables them in the exact source prepared for submission.

```sh
make check
make install PREFIX="$HOME/.local"
```

`PREFIX`, `DESTDIR`, and `INCLUDEDIR` are supported. The library has no runtime
dependencies. Logging levels, files, assertions, rate limits, crash handling,
and telemetry are intentionally outside version zero.
