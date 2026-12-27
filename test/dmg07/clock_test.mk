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
