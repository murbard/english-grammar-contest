CXX ?= g++
CXXFLAGS ?= -O3 -std=c++17 -Wall -Wextra -Wpedantic
LDLIBS ?= -lgmpxx -lgmp -lmpfr

SRCS = src/gfc_decode.cpp src/gfc_validate.cpp src/gfc_engine.cpp src/main.cpp
HDRS = src/gfc_types.hpp src/gfc_engine.hpp src/unicode_case_16_0_0.hpp

.PHONY: all test clean

all: gfc

gfc: $(SRCS) $(HDRS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $@ $(LDLIBS)

test: gfc
	python3 -m unittest discover -s tests -v

clean:
	rm -f gfc
