# Cross-platform Makefile for Final Project B (12-Floor 3-Elevator Simulator)
# Windows (MinGW): mingw32-make
# Linux / WSL / macOS: make

ifeq ($(origin CC),default)
    CC := gcc
endif
AR      ?= ar
CFLAGS  := -std=c11 -O2 -Wall -Wextra -Wpedantic -Wshadow -Werror -Isrc
BUILD   := build_make

CORE_OBJS := $(BUILD)/sim.o
APP_OBJS  := $(BUILD)/main.o $(BUILD)/ui.o
TEST_OBJ  := $(BUILD)/test_elevator.o

ifeq ($(OS),Windows_NT)
    EXE      := .exe
    PDC_DIR  := third_party/pdcurses
    PDC_SRCS := $(wildcard $(PDC_DIR)/pdcurses/*.c) $(wildcard $(PDC_DIR)/wincon/*.c)
    PDC_OBJS := $(patsubst %.c,$(BUILD)/pdc/%.o,$(notdir $(PDC_SRCS)))
    PDC_LIB  := $(BUILD)/libpdcurses.a
    UI_INC   := -isystem $(PDC_DIR)
    UI_LIBS  := $(PDC_LIB) -luser32
    LDFLAGS  := -static-libgcc
    MKDIR_P  = if not exist "$(subst /,\,$(1))" mkdir "$(subst /,\,$(1))"
    RM_RF    = if exist "$(subst /,\,$(1))" rmdir /s /q "$(subst /,\,$(1))"
else
    EXE      :=
    PDC_LIB  :=
    UI_INC   :=
    UI_LIBS  := -lncurses
    LDFLAGS  :=
    MKDIR_P  = mkdir -p "$(1)"
    RM_RF    = rm -rf "$(1)"
endif

TARGET_APP  := elevator_sim$(EXE)
TARGET_TEST := test_elevator$(EXE)

.PHONY: all test clean

all: $(TARGET_APP) $(TARGET_TEST)

test: $(TARGET_TEST)
	./$(TARGET_TEST)

$(TARGET_APP): $(CORE_OBJS) $(APP_OBJS) $(PDC_LIB)
	$(CC) $(LDFLAGS) -o $@ $(CORE_OBJS) $(APP_OBJS) $(UI_LIBS)

$(TARGET_TEST): $(CORE_OBJS) $(TEST_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(CORE_OBJS) $(TEST_OBJ)

$(BUILD)/sim.o: src/sim.c src/sim.h
	@$(call MKDIR_P,$(BUILD))
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/ui.o: src/ui.c src/ui.h src/sim.h
	@$(call MKDIR_P,$(BUILD))
	$(CC) $(CFLAGS) $(UI_INC) -c $< -o $@

$(BUILD)/main.o: src/main.c src/sim.h src/ui.h
	@$(call MKDIR_P,$(BUILD))
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/test_elevator.o: tests/test_elevator.c src/sim.h
	@$(call MKDIR_P,$(BUILD))
	$(CC) $(CFLAGS) -c $< -o $@

ifeq ($(OS),Windows_NT)
$(PDC_LIB): $(PDC_OBJS)
	$(AR) rcs $@ $^

$(BUILD)/pdc/%.o: $(PDC_DIR)/pdcurses/%.c
	@$(call MKDIR_P,$(BUILD)/pdc)
	$(CC) -std=gnu99 -O2 -w -I$(PDC_DIR) -c $< -o $@

$(BUILD)/pdc/%.o: $(PDC_DIR)/wincon/%.c
	@$(call MKDIR_P,$(BUILD)/pdc)
	$(CC) -std=gnu99 -O2 -w -I$(PDC_DIR) -c $< -o $@
endif

clean:
	@$(call RM_RF,$(BUILD))
ifeq ($(OS),Windows_NT)
	@if exist "$(TARGET_APP)" del /q "$(TARGET_APP)"
	@if exist "$(TARGET_TEST)" del /q "$(TARGET_TEST)"
else
	@rm -f "$(TARGET_APP)" "$(TARGET_TEST)"
endif
