#pragma once

#include <iosfwd>
#include <memory>

namespace c0 {

class Driver;
class Program;

class TypeChecker {
public:
  explicit TypeChecker(Driver &driver);
  ~TypeChecker();

  TypeChecker(const TypeChecker &) = delete;
  TypeChecker &operator=(const TypeChecker &) = delete;

  bool check(Program &program);
  void dump_symbol_table(std::ostream &os) const;
  void dump_symbols_json(std::ostream &os) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace c0
