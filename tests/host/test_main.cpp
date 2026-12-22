#include "test_support.hpp"

#include <cstddef>
#include <iostream>

namespace host_tests {
std::vector<Test>& all_tests() {
  static std::vector<Test> tests;
  return tests;
}
Register::Register(const char* name, std::function<void()> test) {
  all_tests().emplace_back(name, std::move(test));
}
}  // namespace host_tests

// With arguments: only the cases whose name contains one of them.
int main(int argc, char** argv) {
  int failures = 0;
  std::size_t case_count = 0;
  for (const auto& [name, test] : host_tests::all_tests()) {
    bool wanted = argc == 1;
    for (int i = 1; i < argc; ++i) wanted = wanted || std::string(name).find(argv[i]) != std::string::npos;
    if (!wanted) continue;
    ++case_count;
    try {
      test();
      std::cout << "PASS " << name << '\n';
    } catch (const std::exception& error) {
      ++failures;
      std::cout << "FAIL " << name << ": " << error.what() << '\n';
    }
  }
  std::cout << case_count << " cases, " << failures
            << " failures\n";
  return failures == 0 && case_count > 0 ? 0 : 1;
}
