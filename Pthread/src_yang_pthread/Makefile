TARGET := ../bin/hw4_pthread
SRC := main.cpp
CXX := g++
# -ffp-contract=off: never fuse multiply-adds, so candidate costs stay
# bit-identical to the sequential baseline (src_yang).
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pthread -ffp-contract=off

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC)

clean:
	rm -f $(TARGET)
