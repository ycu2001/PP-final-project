BIN_DIR ?= ../bin
MPI_TARGET ?= $(BIN_DIR)/main_mpi

MPICXX ?= mpicxx
CXXFLAGS ?= -O2 -Wall -Wextra

.PHONY: all mpi clean

all: mpi

mpi: $(MPI_TARGET)

$(MPI_TARGET): main_mpi.cpp Makefile
	@mkdir -p "$(@D)"
	$(MPICXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

clean:
	rm -f "$(MPI_TARGET)"
