#define PEEK_COMPILED 1
#include "../peek.hpp"

int odr_probe()
{
    return peek::format(1) == "1" ? 1 : 0;
}
