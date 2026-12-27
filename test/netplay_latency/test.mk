# Reuse the normal Gambatte build flags and objects. Example:
# make -B -f Makefile -f test/netplay_latency/test.mk -j8 HAVE_NETWORK=1 latency-test
LATENCY_TEST_BIN ?= /tmp/gambatte-netplay-latency-test$(EXE_EXT)
PYTHON ?= python3
.PHONY: latency-test
latency-test: $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $(LATENCY_TEST_BIN) test/netplay_latency/latency_test.cpp $(OBJECTS) $(LIBS) $(LDFLAGS)
	$(PYTHON) test/netplay_latency/check.py $(LATENCY_TEST_BIN)
