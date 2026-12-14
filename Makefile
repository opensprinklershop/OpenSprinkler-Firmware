CXX=g++
# -std=gnu++17
VERSION?=OSPI
CXXFLAGS=-std=gnu++14 -D$(VERSION) -DSMTP_OPENSSL -DHAVE_TINY_WEBSOCKETS -Wall -include string.h -include cstdint -Iexternal/TinyWebsockets/tiny_websockets_lib/include -Iexternal/OpenThings-Framework-Firmware-Library/ -Iexternal/influxdb-cpp/
LD=$(CXX)
LIBS=pthread mosquitto ssl crypto i2c gpiod
LDFLAGS=$(addprefix -l,$(LIBS))
BINARY=OpenSprinkler
SOURCES=main.cpp psram_utils.cpp osinfluxdb.cpp sensor_fyta.cpp sensor_gardena.cpp sensor_remote_json.cpp OpenSprinkler.cpp notifier.cpp irrigation_logic.cpp irrigation_ext.cpp program.cpp opensprinkler_server.cpp utils.cpp weather.cpp gpio.cpp mqtt.cpp smtp.c RCSwitch.cpp $(wildcard external/TinyWebsockets/tiny_websockets_lib/src/*.cpp) $(wildcard external/OpenThings-Framework-Firmware-Library/*.cpp)
HEADERS=$(wildcard *.h) $(wildcard *.hpp)
OBJECTS=$(addsuffix .o,$(basename $(SOURCES)))

.PHONY: all
all: $(BINARY)

%.o: %.cpp %.c $(HEADERS)
	$(CXX) -c -o "$@" $(CXXFLAGS) "$<"

$(BINARY): $(OBJECTS)
	$(CXX) -o $(BINARY) $(OBJECTS) $(LDFLAGS)

# host tests of the platform independent irrigation logic (ET0, water balance,
# leak decision, crop steering); needs only a C++ compiler
.PHONY: test
test:
	$(CXX) -std=gnu++14 -Wall -I. -o tests/test_irrigation_logic tests/test_irrigation_logic.cpp irrigation_logic.cpp -lm
	./tests/test_irrigation_logic
	$(CXX) -std=gnu++14 -Wall -I. -o tests/test_rs485_address tests/test_rs485_address.cpp
	./tests/test_rs485_address
	$(CXX) -std=gnu++14 -Wall -I. -o tests/test_substrate_model tests/test_substrate_model.cpp -lm
	./tests/test_substrate_model

.PHONY: clean
clean:
	rm -f $(OBJECTS) $(BINARY)

.PHONY: container
container:
	docker build .
