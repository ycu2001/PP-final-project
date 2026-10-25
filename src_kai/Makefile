# Compiler
CXX = g++

# Base flags
CXXFLAGS = -std=c++17 -Wall -Wextra -fopenmp
LDFLAGS  = -fopenmp

# ASan / Debug flags
SAN_FLAGS = -fsanitize=address -fno-omit-frame-pointer
DBG_FLAGS = -g -O1

# Files
SRCS := $(wildcard *.cpp)
OBJS := $(SRCS:.cpp=.o)
DEPS := $(SRCS:.cpp=.d)

# Target
TARGET = hw4
BINDIR = ../bin
OUT = $(BINDIR)/$(TARGET)

# Default rule (release)
all: CXXFLAGS += -O2
all: $(OUT)

$(BINDIR):
	mkdir -p $(BINDIR)

# Release build
$(OUT): $(OBJS) | $(BINDIR)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $^

# ASan debug build
asan: CXXFLAGS += $(DBG_FLAGS) $(SAN_FLAGS) -DDEBUG
asan: LDFLAGS  += $(SAN_FLAGS)
asan: clean $(OUT)

# Legacy debug build (no sanitizer)
debug: CXXFLAGS += -g -O0 -DDEBUG
debug: clean $(OUT)

# Pattern rule for object files
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Include dependencies
-include $(DEPS)

# Clean
clean:
	rm -f $(OBJS) $(DEPS) $(OUT)

.PHONY: all debug asan clean
