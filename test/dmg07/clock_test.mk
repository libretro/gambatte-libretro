# Additional makefile for the standalone real-CPU test; reuse the exact
# object flags and platform link libraries of Gambatte's normal build.
# From the repository root:
# make -f Makefile -f test/dmg07/clock_test.mk -j8 HAVE_NETWORK=1 clock-test
TEST_BIN ?= /tmp/gambatte-dmg07-clock-test$(EXE_EXT)

.PHONY: clock-test
clock-test: $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $(TEST_BIN) test/dmg07/clock_test.cpp $(OBJECTS) $(LIBS) $(LDFLAGS)
	$(TEST_BIN)

NETPACKET_TEST_BIN ?= /tmp/gambatte-dmg07-libretro-test$(EXE_EXT)
.PHONY: netpacket-test
netpacket-test: $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $(NETPACKET_TEST_BIN) test/dmg07/libretro_test.cpp $(OBJECTS) $(LIBS) $(LDFLAGS)
	$(NETPACKET_TEST_BIN)

# Optional filesystem regression for both kinds of DMG-07 traces.
PYTHON ?= python3
.PHONY: netpacket-trace-test
netpacket-trace-test: $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $(NETPACKET_TEST_BIN) test/dmg07/libretro_test.cpp $(OBJECTS) $(LIBS) $(LDFLAGS)
	$(PYTHON) test/dmg07/check_traces.py $(NETPACKET_TEST_BIN)

# Standalone tests use the same compiler (including any sanitizer flags)
# as the real-core tests, but do not require the core objects.
HUB_TEST_BIN ?= /tmp/gambatte-dmg07-hub-test$(EXE_EXT)
TRANSPORT_TEST_BIN ?= /tmp/gambatte-dmg07-transport-test$(EXE_EXT)
ADAPTER_TEST_BIN ?= /tmp/gambatte-dmg07-netpacket-test$(EXE_EXT)
DMG07_UNIT_FLAGS = -std=c++98 -Wall -Wextra -Werror -pedantic -O2

# Windows GetProcAddress returns FARPROC; the adapter intentionally casts it
# to the typed timer API. Keep the warning, but do not treat it as an error.
ifeq ($(platform),win)
DMG07_ADAPTER_FLAGS = -Wno-error=cast-function-type
endif

.PHONY: dmg07-unit-test
dmg07-unit-test:
	$(CXX) $(DMG07_UNIT_FLAGS) -o $(HUB_TEST_BIN) test/dmg07/hub_test.cpp
	$(HUB_TEST_BIN)
	$(CXX) $(DMG07_UNIT_FLAGS) -o $(TRANSPORT_TEST_BIN) test/dmg07/transport_test.cpp
	$(TRANSPORT_TEST_BIN)
	$(CXX) $(DMG07_UNIT_FLAGS) $(DMG07_ADAPTER_FLAGS) -Ilibgambatte/libretro -Ilibgambatte/src -Ilibgambatte/libretro-common/include -o $(ADAPTER_TEST_BIN) test/dmg07/netpacket_test.cpp
	$(ADAPTER_TEST_BIN)

# The trace test runs the complete Libretro integration test with several
# filesystem configurations. Do not run netpacket-test in parallel with it,
# as they build the same executable.
.PHONY: dmg07-test
dmg07-test: dmg07-unit-test clock-test netpacket-trace-test
