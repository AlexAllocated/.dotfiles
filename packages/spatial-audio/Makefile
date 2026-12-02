CC ?= cc
CFLAGS ?= -O2 -g
BUILD ?= build
MY_SOFA ?= $(shell pkg-config --variable=libdir libmysofa)/libmysofa.so
SOFA ?= $(shell pkg-config --variable=prefix libmysofa)/share/libmysofa/MIT_KEMAR_normal_pinna.sofa
COMMON = -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -I$(BUILD)

.PHONY: all check clean host tracking
all: $(BUILD)/test-recording $(BUILD)/test-export $(BUILD)/test-emitter $(BUILD)/test-render $(BUILD)/test-transport $(BUILD)/test-pose $(BUILD)/test-alignment $(BUILD)/test-bridge
host: $(BUILD)/spatial-host $(BUILD)/spatial-scene

$(BUILD)/spatial-host: host.c filter.c filter.h bridge.c bridge.h alignment.c alignment.h transport.c render.c spatial.h emitter.h transport.h scene.h $(BUILD)/hrtf_data.h $(BUILD)/tracking.o $(BUILD)/pose.o
	$(CC) $(COMMON) $(CFLAGS) $(shell pkg-config --cflags libpipewire-0.3) host.c filter.c bridge.c alignment.c transport.c render.c $(BUILD)/tracking.o $(BUILD)/pose.o -lm -pthread -lstdc++ $(shell pkg-config --libs libpipewire-0.3 openvr) -o $@

$(BUILD):
	mkdir -p $@

$(BUILD)/hrtf_data.h: generate_hrtf.py | $(BUILD)
	python3 $< $(MY_SOFA) $(SOFA) $@

$(BUILD)/test-render: render.c spatial.h emitter.h test_render.c $(BUILD)/hrtf_data.h
	$(CC) $(COMMON) $(CFLAGS) render.c test_render.c -lm -o $@

$(BUILD)/test-transport: transport.c transport.h spatial.h emitter.h test_transport.c | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) transport.c test_transport.c -lm -o $@

check: all
	$(BUILD)/test-recording
	$(BUILD)/test-export
	$(BUILD)/test-emitter
	$(BUILD)/test-render
	$(BUILD)/test-transport
	$(BUILD)/test-pose
	$(BUILD)/test-alignment
	$(BUILD)/test-bridge

clean:
	rm -rf $(BUILD)

$(BUILD)/send-scene: send-scene.c transport.c transport.h render.c spatial.h emitter.h $(BUILD)/hrtf_data.h
	$(CC) $(COMMON) $(CFLAGS) transport.c render.c send-scene.c -lm -o $@

$(BUILD)/test-pose: pose.c tracking.h spatial.h emitter.h test_pose.c | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) pose.c test_pose.c -lm -o $@

$(BUILD)/pose.o: pose.c tracking.h spatial.h emitter.h | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) -c pose.c -o $@

tracking: $(BUILD)/pose-monitor
$(BUILD)/tracking.o: tracking.cpp tracking.h spatial.h emitter.h | $(BUILD)
	$(CXX) -std=c++17 -Wall -Wextra -Werror $(CFLAGS) $(shell pkg-config --cflags openvr) -c tracking.cpp -o $@
$(BUILD)/pose-monitor: pose-monitor.cpp tracking.cpp tracking.h $(BUILD)/pose.o
	$(CXX) -std=c++17 -Wall -Wextra -Werror $(CFLAGS) $(shell pkg-config --cflags openvr) tracking.cpp pose-monitor.cpp $(BUILD)/pose.o $(shell pkg-config --libs openvr) -pthread -o $@

$(BUILD)/test-alignment: alignment.c alignment.h render.c spatial.h emitter.h transport.c transport.h scene.h test_alignment.c $(BUILD)/hrtf_data.h
	$(CC) $(COMMON) $(CFLAGS) alignment.c render.c transport.c test_alignment.c -lm -o $@

$(BUILD)/test-bridge: bridge.c bridge.h alignment.c alignment.h render.c spatial.h emitter.h transport.c transport.h scene.h test_bridge.c $(BUILD)/hrtf_data.h
	$(CC) $(COMMON) $(CFLAGS) bridge.c alignment.c render.c transport.c test_bridge.c -lm -o $@

$(BUILD)/test-emitter: render.c spatial.h emitter.h test_emitter.c $(BUILD)/hrtf_data.h
	$(CC) $(COMMON) $(CFLAGS) render.c test_emitter.c -lm -o $@

$(BUILD)/test-export: export.c export.h transport.c transport.h spatial.h emitter.h scene.h test_export.c | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) export.c transport.c test_export.c -lm -pthread -o $@

$(BUILD)/test-recording: recording.c inspect.c recording.h transport.c transport.h scene.h spatial.h emitter.h test_recording.c | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) recording.c inspect.c transport.c test_recording.c -lm -o $@

$(BUILD)/spatial-scene: scene-file.c recording.c inspect.c recording.h transport.c transport.h spatial.h emitter.h scene.h | $(BUILD)
	$(CC) $(COMMON) $(CFLAGS) scene-file.c recording.c inspect.c transport.c -lm -o $@
