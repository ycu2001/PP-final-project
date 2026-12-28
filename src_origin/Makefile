TARGET := ../bin/serial
SRC := main.cpp
CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC)

clean:
	rm -f $(TARGET)
