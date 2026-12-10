# Shields' filter conversion is portable C++: its tests build and run on any
# host with a C++17 compiler, Haiku or not (make -C tests). shields-convert
# writes the rule lists for real filter lists, for check-rules.py.
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O1 -Wall -Wextra

all: shields-test shields-convert
	./shields-test

shields-test: ShieldsFiltersTest.cpp ../src/shields/ShieldsFilters.cpp ../src/shields/ShieldsFilters.h
	$(CXX) $(CXXFLAGS) -o $@ ShieldsFiltersTest.cpp ../src/shields/ShieldsFilters.cpp

shields-convert: shields-convert.cpp ../src/shields/ShieldsFilters.cpp ../src/shields/ShieldsFilters.h
	$(CXX) $(CXXFLAGS) -O2 -o $@ shields-convert.cpp ../src/shields/ShieldsFilters.cpp

clean:
	rm -f shields-test shields-convert

.PHONY: all clean
