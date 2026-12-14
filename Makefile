CXX      = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude
LDFLAGS  = -lzmq -lws2_32

PROGS    = control.exe worker.exe
COMMON_OBJS = build/protocol.o build/zmq_utils.o build/win_utils.o

.PHONY: all clean

all: $(PROGS)

control.exe: build/control.o build/topology.o $(COMMON_OBJS)
	$(CXX) build/control.o build/topology.o $(COMMON_OBJS) -o $@ $(LDFLAGS)

worker.exe: build/worker.o $(COMMON_OBJS)
	$(CXX) build/worker.o $(COMMON_OBJS) -o $@ $(LDFLAGS)

build/%.o: src/%.cpp include/*.h | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir build

clean:
	-rm -rf build $(PROGS) 2>/dev/null || (del /f /q $(PROGS) & rmdir /s /q build)
