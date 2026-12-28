TARGET := ../hw4
SRC := main_omp.cpp
CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -fopenmp
LDFLAGS := -fopenmp

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $(SRC) $(LDFLAGS)

clean:
	rm -f $(TARGET)
