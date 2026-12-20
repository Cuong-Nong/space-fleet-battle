CC = gcc
CPPFLAGS += -Isrc
CFLAGS += -std=gnu11 -Wall -Wextra -g -pthread
LDLIBS += -pthread
BUILD = build
CORE = $(patsubst src/%.c,$(BUILD)/%.o,$(filter-out src/server.c src/client.c src/test_%.c,$(wildcard src/*.c)))
TESTS = $(patsubst src/%.c,%,$(wildcard src/test_*.c))
PROGRAMS = server client $(TESTS)

.PHONY: all clean test coverage
all: $(PROGRAMS)

$(BUILD)/%.o: src/%.c
	mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

server: $(BUILD)/server.o $(CORE)
client: $(BUILD)/client.o $(BUILD)/protocol.o
$(TESTS): %: $(BUILD)/%.o $(CORE)

$(PROGRAMS):
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Run tests away from the live user database and server log.
test: $(TESTS)
	@set -e; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	mkdir "$$tmp/logs"; cp -r data "$$tmp/"; \
	for test in $(TESTS); do \
		echo "== $$test =="; (cd "$$tmp" && "$(CURDIR)/$$test"); \
	done

coverage:
	$(MAKE) clean
	$(MAKE) CFLAGS="$(CFLAGS) --coverage" LDFLAGS="$(LDFLAGS) --coverage" test
	gcov -o $(BUILD) $(CORE:$(BUILD)/%.o=src/%.c)
	$(MAKE) clean-objects

.PHONY: clean-objects
clean-objects:
	rm -f build/*.o build/*.d build/*.gcno build/*.gcda

clean: clean-objects
	rm -f $(PROGRAMS) *.gcov

-include $(wildcard $(BUILD)/*.d)
