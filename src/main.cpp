#include "c0/codegen/llvm_emitter.h"
#include "c0/driver.h"
#include "c0/ir/tac_gen.h"
#include "c0/ir/tac_opt.h"
#include "c0/ir/tac_printer.h"
#include "c0/typecheck/typechecker.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifndef C0_RUNTIME_DIR
#define C0_RUNTIME_DIR "runtime"
#endif

namespace {

void print_usage(const char *prog) {
  std::cout
      << "Usage: " << prog << " [options] <file.c0>\n"
      << "Options:\n"
      << "  --dump-ast         Print AST to stdout upon successful parse\n"
      << "  --dump-symtab      Print symbol table after successful typechecking\n"
      << "  --emit-tac         Emit Three-Address Code quadruples\n"
      << "  --emit-llvm        Emit LLVM IR (.ll)\n"
      << "  --emit-asm         Emit target assembly (.s) via llc\n"
      << "  --opt              Enable TAC optimization passes before codegen\n"
      << "  --dump-opt-stats   Print TAC optimizer counters to stderr\n"
      << "  -o <path>          Write output to <path> (or link ELF binary if no --emit-* flag)\n"
      << "  --runtime <path>   Override path to runtime directory or c0_runtime.c\n"
      << "  --benchmark <N>    Run parsing and typechecking N times in-process\n"
      << "  -h, --help         Show this help message\n";
}

class TempLlFile {
public:
  TempLlFile() : path_("/tmp/c0c_XXXXXX.ll") {
    int fd = mkstemps(path_.data(), 3);
    if (fd >= 0) {
      close(fd);
    } else {
      path_.clear();
    }
  }

  ~TempLlFile() {
    if (!path_.empty()) {
      std::error_code ec;
      std::filesystem::remove(path_, ec);
    }
  }

  TempLlFile(const TempLlFile &) = delete;
  TempLlFile &operator=(const TempLlFile &) = delete;

  const std::string &path() const noexcept { return path_; }
  bool valid() const noexcept { return !path_.empty(); }

private:
  std::string path_;
};

int run_subprocess(const std::vector<std::string> &args) {
  if (args.empty()) {
    return 1;
  }
  pid_t pid = fork();
  if (pid < 0) {
    std::cerr << "Error: fork failed\n";
    return 1;
  }
  if (pid == 0) {
    std::vector<char *> c_args;
    c_args.reserve(args.size() + 1);
    for (const std::string &s : args) {
      c_args.push_back(const_cast<char *>(s.c_str()));
    }
    c_args.push_back(nullptr);
    execvp(c_args[0], c_args.data());
    _exit(127);
  }

  int status = 0;
  if (waitpid(pid, &status, 0) < 0) {
    std::cerr << "Error: waitpid failed\n";
    return 1;
  }
  if (WIFEXITED(status)) {
    return WEXITSTATUS(status);
  }
  return 1;
}

bool write_text_file(const std::string &path, const std::string &content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    std::cerr << "Error: Could not write output file: " << path << "\n";
    return false;
  }
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  return out.good();
}

} // namespace

int main(int argc, char *argv[]) {
  if (argc < 2) {
    print_usage(argv[0]);
    return 1;
  }

  std::string filepath;
  std::string output_path;
  std::string runtime_override;
  bool dump_ast = false;
  bool dump_symtab = false;
  bool emit_tac_flag = false;
  bool emit_llvm_flag = false;
  bool emit_asm_flag = false;
  bool run_opt = false;
  bool dump_opt_stats = false;
  int benchmark_iters = 1;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--dump-ast") {
      dump_ast = true;
    } else if (arg == "--dump-symtab") {
      dump_symtab = true;
    } else if (arg == "--emit-tac") {
      emit_tac_flag = true;
    } else if (arg == "--emit-llvm") {
      emit_llvm_flag = true;
    } else if (arg == "--emit-asm") {
      emit_asm_flag = true;
    } else if (arg == "--opt") {
      run_opt = true;
    } else if (arg == "--dump-opt-stats") {
      dump_opt_stats = true;
    } else if (arg == "-o" && i + 1 < argc) {
      output_path = argv[++i];
    } else if (arg == "--runtime" && i + 1 < argc) {
      runtime_override = argv[++i];
    } else if (arg == "--benchmark" && i + 1 < argc) {
      benchmark_iters = std::stoi(argv[++i]);
    } else if (arg == "-h" || arg == "--help") {
      print_usage(argv[0]);
      return 0;
    } else if (!arg.empty() && arg[0] == '-') {
      std::cerr << "Unknown option: " << arg << "\n";
      print_usage(argv[0]);
      return 1;
    } else {
      filepath = arg;
    }
  }

  if (filepath.empty()) {
    std::cerr << "Error: No input file specified.\n";
    print_usage(argv[0]);
    return 1;
  }

  const int emit_modes = static_cast<int>(emit_tac_flag) +
                         static_cast<int>(emit_llvm_flag) +
                         static_cast<int>(emit_asm_flag);
  if (emit_modes > 1) {
    std::cerr << "Error: --emit-tac, --emit-llvm, and --emit-asm are mutually exclusive.\n";
    return 1;
  }

  if (benchmark_iters > 1) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
      std::cerr << "Error: Could not open file: " << filepath << "\n";
      return 1;
    }
    std::string source((std::istreambuf_iterator<char>(file)),
                       std::istreambuf_iterator<char>());

    int exit_code = 0;
    for (int iter = 0; iter < benchmark_iters; ++iter) {
      c0::Driver driver;
      bool parse_ok =
          driver.parse_string(source, filepath) && !driver.has_errors();
      if (!parse_ok) {
        exit_code = 1;
        continue;
      }
      c0::TypeChecker type_checker(driver);
      if (!driver.ast() || !type_checker.check(*driver.ast())) {
        exit_code = 1;
        continue;
      }
      exit_code = 0;
    }
    return exit_code;
  }

  c0::Driver driver;
  bool success = driver.parse_file(filepath);

  if (driver.has_errors()) {
    driver.print_diagnostics(std::cerr);
    return 1;
  }

  if (!success) {
    std::cerr << "Parsing failed without specific diagnostics.\n";
    return 1;
  }

  c0::TypeChecker type_checker(driver);
  if (!driver.ast() || !type_checker.check(*driver.ast())) {
    driver.print_diagnostics(std::cerr);
    return 1;
  }

  if (dump_ast && driver.ast()) {
    driver.ast()->dump(std::cout);
  }
  if (dump_symtab) {
    type_checker.dump_symbol_table(std::cout);
  }

  const bool run_backend =
      emit_tac_flag || emit_llvm_flag || emit_asm_flag || !output_path.empty();
  if (!run_backend) {
    return 0;
  }

  c0::TacProgram tac = c0::generate_tac(*driver.ast(), driver.symbols(),
                                        driver.type_context());
  if (run_opt) {
    const c0::TacOptStats stats = c0::optimize_tac(tac);
    if (dump_opt_stats) {
      std::cerr << "[c0c opt] quads: " << stats.quads_before << " -> "
                << stats.quads_after << " | folded=" << stats.folded_constants
                << " algebraic=" << stats.algebraic_simplifications
                << " propagated=" << stats.propagated_values
                << " branches=" << stats.simplified_branches
                << " dead_quads=" << stats.eliminated_dead_quads
                << " dead_blocks=" << stats.eliminated_dead_blocks
                << " iters=" << stats.iterations << "\n";
    }
  }

  if (emit_tac_flag) {
    if (output_path.empty() || output_path == "-") {
      c0::emit_tac(tac, driver.symbols(), std::cout);
    } else {
      std::ostringstream oss;
      c0::emit_tac(tac, driver.symbols(), oss);
      if (!write_text_file(output_path, oss.str())) {
        return 1;
      }
    }
    return 0;
  }

  std::ostringstream ll_buf;
  c0::emit_llvm_ir(tac, driver.symbols(), filepath, ll_buf);
  const std::string ll_text = ll_buf.str();

  if (emit_llvm_flag) {
    if (output_path.empty() || output_path == "-") {
      std::cout << ll_text;
    } else if (!write_text_file(output_path, ll_text)) {
      return 1;
    }
    return 0;
  }

  TempLlFile tmp_ll;
  if (!tmp_ll.valid() || !write_text_file(tmp_ll.path(), ll_text)) {
    std::cerr << "Error: Failed to create temporary LLVM IR file.\n";
    return 1;
  }

  if (emit_asm_flag) {
    const std::string asm_out = output_path.empty() ? "-" : output_path;
    const int rc = run_subprocess({"llc", tmp_ll.path(), "-o", asm_out});
    if (rc != 0) {
      std::cerr << "Error: llc assembly generation failed (exit " << rc
                << ").\n";
      return 1;
    }
    return 0;
  }

  // Default when `-o <bin>` is supplied without `--emit-*`: link native ELF.
  namespace fs = std::filesystem;
  const fs::path rt_base =
      runtime_override.empty() ? fs::path(C0_RUNTIME_DIR)
                               : fs::path(runtime_override);
  fs::path rt_c = fs::is_directory(rt_base) ? (rt_base / "c0_runtime.c") : rt_base;
  if (!fs::exists(rt_c) && runtime_override.empty()) {
    rt_c = fs::path("runtime/c0_runtime.c");
  }
  if (!fs::exists(rt_c)) {
    std::cerr << "Error: Runtime source not found at " << rt_c << "\n";
    return 1;
  }
  const fs::path rt_dir = rt_c.parent_path();
  const int rc = run_subprocess(
      {"clang", tmp_ll.path(), rt_c.string(), "-I" + rt_dir.string(), "-o",
       output_path});
  if (rc != 0) {
    std::cerr << "Error: clang link failed (exit " << rc << ").\n";
    return 1;
  }
  return 0;
}
