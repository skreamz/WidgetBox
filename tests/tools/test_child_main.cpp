// A tiny child process for the process-launcher tests: see tests/common/test_child.hpp.
#include "test_child.hpp"

int main(int argc, char** argv) {
  const int code = runChildMode(argc, argv);
  return code < 0 ? 2 : code;
}
