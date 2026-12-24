VERSION     := 0.1.0
CXX         ?= g++
CC          ?= gcc
AR          ?= ar
ARFLAGS     := rcs

SRC_DIR     := src
BUILD_DIR   := build
BIN_DIR     := bin
INCLUDE_DIR := $(SRC_DIR)/include
TARGET      := 13sql
LIB_TARGET  := $(BUILD_DIR)/lib13sql.a

PREFIX      ?= /usr/local
BIN_INSTALL := $(PREFIX)/bin
LIB_INSTALL := $(PREFIX)/lib
INC_INSTALL := $(PREFIX)/include/13sql

CXXFLAGS := -Wall -Wextra -Werror -pedantic -std=c++17
CFLAGS   := -Wall -Wextra -Werror -pedantic -std=c17
CPPFLAGS := -I$(INCLUDE_DIR) -I$(SRC_DIR) -DTHIRTEEN_SQL_VERSION=\"$(VERSION)\"

RELEASE_FLAGS := -O2 -DNDEBUG
DEBUG_FLAGS   := -g -O0 \
                 -fsanitize=address -fsanitize=undefined \
                 -fno-omit-frame-pointer
DEBUG_LDFLAGS := -fsanitize=address -fsanitize=undefined

LIB_SRCS  := $(shell find $(SRC_DIR) -name '*.cpp' ! -name 'main.cpp')
C_SRCS    := $(shell find $(SRC_DIR) -name '*.c')
MAIN_SRCS := $(SRC_DIR)/main.cpp $(LIB_SRCS)

LIB_RELEASE_OBJS := $(LIB_SRCS:$(SRC_DIR)/%.cpp=$(BUILD_DIR)/release/%.o) \
                    $(C_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/release/%.o)
RELEASE_OBJS     := $(BUILD_DIR)/release/main.o $(LIB_RELEASE_OBJS)
DEBUG_OBJS       := $(MAIN_SRCS:$(SRC_DIR)/%.cpp=$(BUILD_DIR)/debug/%.o) \
                    $(C_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/debug/%.o)
ALL_DEPS         := $(RELEASE_OBJS:.o=.d) $(DEBUG_OBJS:.o=.d)

FORMAT_FILES := $(shell find $(SRC_DIR) \
                  \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' -o -name '*.c' \))
TIDY_SRCS    := $(shell find $(SRC_DIR) -name '*.cpp')

TEST_DIR      := $(BUILD_DIR)/tests
TEST_BP_BIN   := $(TEST_DIR)/test_buffer_pool
TEST_QR_BIN   := $(TEST_DIR)/test_query_renderer
TEST_PG_BIN   := $(TEST_DIR)/test_pager
TEST_ENG_BIN  := $(TEST_DIR)/test_engine

all: $(BIN_DIR)/$(TARGET)
	@echo "[release] $(BIN_DIR)/$(TARGET)"

lib: $(LIB_TARGET)
	@echo "[lib] $(LIB_TARGET)"

$(LIB_TARGET): $(LIB_RELEASE_OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $^

$(BIN_DIR)/$(TARGET): $(RELEASE_OBJS)
	@mkdir -p $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(RELEASE_FLAGS) $^ -o $@

debug: $(BIN_DIR)/$(TARGET)-debug
	@echo "[debug] $(BIN_DIR)/$(TARGET)-debug"

$(BIN_DIR)/$(TARGET)-debug: $(DEBUG_OBJS)
	@mkdir -p $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(DEBUG_FLAGS) $(DEBUG_LDFLAGS) $^ -o $@

$(BUILD_DIR)/release/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(RELEASE_FLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/debug/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEBUG_FLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/release/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(RELEASE_FLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/debug/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEBUG_FLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

-include $(ALL_DEPS)

$(TEST_BP_BIN): tests/test_buffer_pool.cpp $(SRC_DIR)/storage_engine/buffer_pool.cpp
	@mkdir -p $(TEST_DIR)
	$(CXX) -Wall -Wextra -std=c++17 $(RELEASE_FLAGS) $(CPPFLAGS) $^ -o $@

$(TEST_QR_BIN): tests/test_query_renderer.cpp $(SRC_DIR)/backend/executor/query_renderer.cpp $(SRC_DIR)/storage_engine/row_storage.cpp
	@mkdir -p $(TEST_DIR)
	$(CXX) -Wall -Wextra -std=c++17 $(RELEASE_FLAGS) $(CPPFLAGS) $^ -o $@

$(TEST_PG_BIN): tests/PAGER_TEST/test_pager.cpp $(SRC_DIR)/backend/storage/pager/pager.cpp
	@mkdir -p $(TEST_DIR)
	$(CXX) -Wall -Wextra -std=c++17 $(RELEASE_FLAGS) $(CPPFLAGS) $^ -o $@

$(TEST_ENG_BIN): tests/test_engine.cpp $(LIB_TARGET)
	@mkdir -p $(TEST_DIR)
	$(CXX) -Wall -Wextra -std=c++17 $(RELEASE_FLAGS) $(CPPFLAGS) $^ -o $@

test: all lib $(TEST_BP_BIN) $(TEST_QR_BIN) $(TEST_PG_BIN) $(TEST_ENG_BIN)
	@set -e; \
	./$(TEST_BP_BIN); \
	./$(TEST_QR_BIN); \
	./$(TEST_ENG_BIN); \
	tmpdir=$$(mktemp -d); \
	trap 'rm -rf "$$tmpdir"' EXIT; \
	(cd "$$tmpdir" && "$(CURDIR)/$(TEST_PG_BIN)"); \
	"$(CURDIR)/$(BIN_DIR)/$(TARGET)" --version; \
	"$(CURDIR)/$(BIN_DIR)/$(TARGET)" --help >/dev/null; \
	out=$$(cd "$$tmpdir" && "$(CURDIR)/$(BIN_DIR)/$(TARGET)" "$(CURDIR)/tests/integration_test.sql"); \
	printf '%s\n' "$$out" | grep -q "table 'users' created"; \
	printf '%s\n' "$$out" | grep -q "Alice"; \
	printf '%s\n' "$$out" | grep -q "Charlie"; \
	printf '%s\n' "$$out" | grep -q "(0 rows in set)"; \
	if command -v python3 >/dev/null 2>&1; then \
		python3 tests/test_parser.py; \
	fi; \
	echo "[test] All tests passed."

run: all
	@./$(BIN_DIR)/$(TARGET) $(ARGS)

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR) dist $(SRC_DIR)/build $(SRC_DIR)/bin

install: all lib
	@mkdir -p $(BIN_INSTALL) $(LIB_INSTALL) $(INC_INSTALL)
	install -m 755 $(BIN_DIR)/$(TARGET) $(BIN_INSTALL)/$(TARGET)
	install -m 644 $(LIB_TARGET) $(LIB_INSTALL)/lib13sql.a
	@cd $(SRC_DIR) && find include parser planner storage_engine -type f \( -name '*.h' -o -name '*.hpp' \) -exec install -D -m 644 {} $(INC_INSTALL)/{} \;
	@echo "Installed $(TARGET) to $(BIN_INSTALL), lib13sql.a to $(LIB_INSTALL), headers to $(INC_INSTALL)"

uninstall:
	rm -f $(BIN_INSTALL)/$(TARGET) $(LIB_INSTALL)/lib13sql.a
	rm -rf $(INC_INSTALL)
	@echo "Uninstalled $(TARGET), lib13sql.a, and headers from $(PREFIX)"

format:
	clang-format -i $(FORMAT_FILES)

format-check:
	clang-format --dry-run --Werror $(FORMAT_FILES)

tidy:
	@if command -v clang-tidy >/dev/null 2>&1; then \
		clang-tidy $(TIDY_SRCS) -- $(CXXFLAGS) $(CPPFLAGS); \
	else \
		echo "clang-tidy not found; install it to run static analysis."; \
	fi

help:
	@echo "Targets:"
	@echo "  make              Build release binary ($(BIN_DIR)/$(TARGET))"
	@echo "  make lib          Build static library ($(LIB_TARGET))"
	@echo "  make debug        Build with ASan and UBSan ($(BIN_DIR)/$(TARGET)-debug)"
	@echo "  make test         Build and run unit tests and SQL smoke test"
	@echo "  make run          Build release and execute (ARGS=file.sql)"
	@echo "  make clean        Remove build artifacts"
	@echo "  make format       Run clang-format on source files"
	@echo "  make format-check Check formatting with clang-format"
	@echo "  make tidy         Run clang-tidy static analysis"
	@echo "  make install      Install binary, library, and headers (PREFIX=$(PREFIX))"
	@echo "  make uninstall    Remove installed files from PREFIX"
	@echo "  make help         Show this message"

.PHONY: all lib debug test run clean install uninstall format format-check tidy help
