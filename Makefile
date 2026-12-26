INSTALL_DIR ?= $(HOME)/.config/waybar/cffi

CXX ?= g++
CC  ?= gcc
WAYLAND_SCANNER ?= wayland-scanner
PKG_CONFIG ?= pkg-config

PKGS := gtk+-3.0 gio-unix-2.0 wayland-client
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PKGS))
PKG_LIBS   := $(shell $(PKG_CONFIG) --libs $(PKGS))

CXXFLAGS ?= -O2 -Wall -Wextra -Wpedantic
CXXFLAGS += -std=c++20 -fPIC -Ibuild $(PKG_CFLAGS)
CFLAGS   ?= -O2 -Wall -Wextra
CFLAGS   += -fPIC -Ibuild $(shell $(PKG_CONFIG) --cflags wayland-client)

TARGET    := libwaybar_active_window.so
BUILD_DIR := build
PROTO_XML := protocols/wlr-foreign-toplevel-management-unstable-v1.xml
PROTO_H   := $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h
PROTO_C   := $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.c
PROTO_O   := $(BUILD_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.o
OBJ       := $(BUILD_DIR)/active_window.o

.PHONY: all clean install uninstall

all: $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(PROTO_H): $(PROTO_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTO_C): $(PROTO_XML) | $(BUILD_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(PROTO_O): $(PROTO_C) $(PROTO_H)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ): src/active_window.cpp src/waybar_cffi_module.h $(PROTO_H) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(TARGET): $(OBJ) $(PROTO_O)
	$(CXX) -shared $(OBJ) $(PROTO_O) -o $@ $(PKG_LIBS)

install: $(TARGET)
	install -Dm755 $(TARGET) $(INSTALL_DIR)/$(TARGET)

uninstall:
	rm -f $(INSTALL_DIR)/$(TARGET)

clean:
	rm -rf $(BUILD_DIR) $(TARGET)
