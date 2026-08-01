CXX ?= c++
CPPFLAGS ?=
CXXFLAGS ?= -std=c++20 -Wall -Wextra -Wpedantic -Werror
PREFIX ?= /usr/local
INCLUDEDIR ?= $(PREFIX)/include
LICENSEDIR ?= $(PREFIX)/share/licenses/peek

ifeq ($(origin CXX),default)
ifneq ($(wildcard /opt/homebrew/opt/llvm/bin/clang++),)
CXX := /opt/homebrew/opt/llvm/bin/clang++
else ifneq ($(wildcard /usr/local/opt/llvm/bin/clang++),)
CXX := /usr/local/opt/llvm/bin/clang++
endif
endif

build := .build

.DEFAULT_GOAL := check
.PHONY: check install clean

check: $(build)/test $(build)/disabled
	@printf '#include <peek.hpp>\nint main() { PEEK(not_valid); }\n' | \
		$(CXX) $(CPPFLAGS) $(CXXFLAGS) -nostdinc++ -I. -x c++ -fsyntax-only -
	@$(build)/test
	@$(build)/disabled

$(build)/test: test/test.cpp test/odr.cpp peek.hpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -I. test/test.cpp test/odr.cpp -o $@

$(build)/disabled: test/disabled.cpp peek.hpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I. $< -o $@

$(build):
	mkdir -p $@

install:
	install -d "$(DESTDIR)$(INCLUDEDIR)" "$(DESTDIR)$(LICENSEDIR)"
	install -m 0644 peek.hpp "$(DESTDIR)$(INCLUDEDIR)/peek.hpp"
	install -m 0644 LICENSE "$(DESTDIR)$(LICENSEDIR)/LICENSE"

clean:
	rm -rf $(build)
