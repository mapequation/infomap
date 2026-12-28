# Set INFOMAP_DIR to your Infomap directory
INFOMAP_DIR = ../../..
INFOMAP_LIB = $(INFOMAP_DIR)/lib/libInfomap.a

CXXFLAGS += -Wall -O3 -std=c++14

EXAMPLES = example file-example mem-example meta-example multi-example

.PHONY: all test clean

all: $(EXAMPLES)

# LDFLAGS carries what the library was linked with, such as OpenMP: `make doctor` in
# INFOMAP_DIR prints it as NATIVE_LDFLAGS, and `make test-cpp-examples` there passes it.
%: %.cpp $(INFOMAP_LIB) Makefile
	$(CXX) $(CXXFLAGS) $< -o $@ -I$(INFOMAP_DIR)/include $(INFOMAP_LIB) $(LDFLAGS)

$(INFOMAP_LIB):
	$(MAKE) -C $(INFOMAP_DIR) build-lib

test: all
	@set -e; for example in $(EXAMPLES); do echo "Running $$example"; ./$$example > /dev/null; done

clean:
	$(RM) $(EXAMPLES) ninetriangles.tree
