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
#include <string_view>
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
      << "  --no-emit          Parse and typecheck only; do not write output files\n"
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

const char *error_code_name(c0::ErrorCode code) {
  switch (code) {
  case c0::ErrorCode::LEX: return "LEX";
  case c0::ErrorCode::SYN: return "SYN";
  case c0::ErrorCode::AST: return "AST";
  case c0::ErrorCode::SEM: return "SEM";
  case c0::ErrorCode::TAC: return "TAC";
  case c0::ErrorCode::LLVM: return "LLVM";
  case c0::ErrorCode::OPT: return "OPT";
  case c0::ErrorCode::OTH: return "OTH";
  }
  return "OTH";
}

void write_json_string(std::ostream &out, std::string_view text) {
  out << '"';
  for (unsigned char ch : text) {
    switch (ch) {
    case '"': out << "\\\""; break;
    case '\\': out << "\\\\"; break;
    case '\b': out << "\\b"; break;
    case '\f': out << "\\f"; break;
    case '\n': out << "\\n"; break;
    case '\r': out << "\\r"; break;
    case '\t': out << "\\t"; break;
    default:
      if (ch < 0x20) {
        out << "\\u00";
        const char hex[] = "0123456789abcdef";
        out << hex[(ch >> 4) & 0xf] << hex[ch & 0xf];
      } else {
        out << static_cast<char>(ch);
      }
    }
  }
  out << '"';
}

const char *tac_op_name(c0::TacOp op) {
  switch (op) {
  case c0::TacOp::Copy: return "COPY";
  case c0::TacOp::Add: return "ADD";
  case c0::TacOp::Sub: return "SUB";
  case c0::TacOp::Mul: return "MUL";
  case c0::TacOp::Div: return "DIV";
  case c0::TacOp::Mod: return "MOD";
  case c0::TacOp::Shl: return "SHL";
  case c0::TacOp::Shr: return "SHR";
  case c0::TacOp::BitAnd: return "BIT_AND";
  case c0::TacOp::BitXor: return "BIT_XOR";
  case c0::TacOp::BitOr: return "BIT_OR";
  case c0::TacOp::Eq: return "EQ";
  case c0::TacOp::Ne: return "NE";
  case c0::TacOp::Lt: return "LT";
  case c0::TacOp::Le: return "LE";
  case c0::TacOp::Gt: return "GT";
  case c0::TacOp::Ge: return "GE";
  case c0::TacOp::Neg: return "NEG";
  case c0::TacOp::BitNot: return "BIT_NOT";
  case c0::TacOp::LogNot: return "LOG_NOT";
  case c0::TacOp::AddrOfFn: return "ADDR_OF_FN";
  case c0::TacOp::Alloc: return "ALLOC";
  case c0::TacOp::AllocArray: return "ALLOC_ARRAY";
  case c0::TacOp::Load: return "LOAD";
  case c0::TacOp::Store: return "STORE";
  case c0::TacOp::FieldAddr: return "FIELD_ADDR";
  case c0::TacOp::IndexAddr: return "INDEX_ADDR";
  case c0::TacOp::Label: return "LABEL";
  case c0::TacOp::Jump: return "GOTO";
  case c0::TacOp::BranchIfTrue: return "IF_TRUE";
  case c0::TacOp::BranchIfFalse: return "IF_FALSE";
  case c0::TacOp::Param: return "PARAM";
  case c0::TacOp::Call: return "CALL";
  case c0::TacOp::CallIndirect: return "CALL_INDIRECT";
  case c0::TacOp::Return: return "RETURN";
  case c0::TacOp::Assert: return "ASSERT";
  case c0::TacOp::Error: return "ERROR";
  case c0::TacOp::Nop: return "NOP";
  }
  return "NOP";
}

void write_tac_operand(std::ostream &out, const c0::Operand &operand,
                       const c0::SymbolTable &symbols) {
  switch (operand.kind) {
  case c0::OperandKind::None:
    out << "null";
    break;
  case c0::OperandKind::Temp:
    out << "\"t" << operand.id << "\"";
    break;
  case c0::OperandKind::Local:
    out << "\"$" << operand.id << "\"";
    break;
  case c0::OperandKind::IntConst:
    out << operand.int_val;
    break;
  case c0::OperandKind::BoolConst:
    out << (operand.bool_val ? "true" : "false");
    break;
  case c0::OperandKind::CharConst:
    write_json_string(out, std::string_view(&operand.char_val, 1));
    break;
  case c0::OperandKind::StringConst:
    write_json_string(out, symbols.resolve(operand.sym_id));
    break;
  case c0::OperandKind::NullConst:
    out << "\"NULL\"";
    break;
  case c0::OperandKind::FuncSymbol:
    {
      std::string value = "@" + std::string(symbols.resolve(operand.sym_id));
      write_json_string(out, value);
    }
    break;
  case c0::OperandKind::Label:
    out << "\"L" << operand.id << "\"";
    break;
  }
}

void write_default_log(const std::string &filepath, bool success,
                       const c0::Driver *driver,
                       const std::vector<c0::ErrorDiagnostic> &errors,
                       bool semantic_ran,
                       const c0::TypeChecker *type_checker,
                       const c0::TacProgram *tac = nullptr) {
  namespace fs = std::filesystem;
  const fs::path input(filepath);
  fs::path log_path = input.parent_path();
  log_path /= input.stem();
  log_path.replace_extension(".log");

  std::ostringstream json;
  json << "{";
  json << "\"source\":";
  write_json_string(json, input.filename().string());
  json << ",\"status\":\"" << (success ? "success" : "failed") << "\",\"errors\":[";

  bool first_error = true;
  if (driver) {
    for (const c0::ErrorDiagnostic &diag : driver->diagnostics()) {
      if (!first_error) json << ",";
      first_error = false;
      json << "{\"code\":\"" << error_code_name(diag.code)
           << "\",\"line\":"
           << (diag.location.line <= 0 ? "null" : std::to_string(diag.location.line))
           << ",\"message\":";
      write_json_string(json, diag.message);
      json << "}";
    }
  }
  for (const c0::ErrorDiagnostic &error : errors) {
    if (!first_error) json << ",";
    first_error = false;
    json << "{\"code\":\"" << error_code_name(error.code)
         << "\",\"line\":"
         << (error.location.line <= 0 ? "null" : std::to_string(error.location.line))
         << ",\"message\":";
    write_json_string(json, error.message);
    json << "}";
  }
  json << "],\"symbols\":";
  if (!semantic_ran || type_checker == nullptr) {
    json << "null";
  } else {
    type_checker->dump_symbols_json(json);
  }

  json << ",\"tac\":";
  if (tac == nullptr) {
    json << "null}";
  } else {
    json << "[";
    bool first_quad = true;
    for (const c0::TacFunction &function : tac->functions) {
      if (!first_quad) json << ",";
      first_quad = false;
      json << "[\"FUNC\",";
      write_json_string(json,
                        driver ? std::string_view(
                                     driver->symbols().resolve(function.name))
                               : std::string_view());
      json << ",null,null]";
      for (const c0::Quad &quad : function.quads) {
        if (quad.op == c0::TacOp::Nop) {
          continue;
        }
        if (!first_quad) json << ",";
        first_quad = false;
        json << "[\"" << tac_op_name(quad.op) << "\",";
        write_tac_operand(json, quad.arg1, driver->symbols());
        json << ",";
        write_tac_operand(json, quad.arg2, driver->symbols());
        json << ",";
        write_tac_operand(json, quad.result, driver->symbols());
        json << "]";
      }
    }
    json << "]}";
  }
  json << "\n";

  std::ofstream out(log_path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    std::cerr << "Error: Could not write log file: " << log_path << "\n";
    return;
  }
  out.write(json.str().data(), static_cast<std::streamsize>(json.str().size()));
  if (!out.good()) {
    std::cerr << "Error: Could not write log file: " << log_path << "\n";
  }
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
  bool no_emit = false;
  bool run_opt = false;
  bool dump_opt_stats = false;
  int benchmark_iters = 1;
  bool benchmark_requested = false;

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
    } else if (arg == "--no-emit") {
      no_emit = true;
    } else if (arg == "--opt") {
      run_opt = true;
    } else if (arg == "--dump-opt-stats") {
      dump_opt_stats = true;
    } else if (arg == "-o" && i + 1 < argc) {
      output_path = argv[++i];
    } else if (arg == "--runtime" && i + 1 < argc) {
      runtime_override = argv[++i];
    } else if (arg == "--benchmark" && i + 1 < argc) {
      benchmark_requested = true;
      try {
        benchmark_iters = std::stoi(argv[++i]);
      } catch (...) {
        std::cerr << "Error: Invalid benchmark iteration count.\n";
        return 1;
      }
      if (benchmark_iters <= 0) {
        std::cerr << "Error: Benchmark iteration count must be positive.\n";
        return 1;
      }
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

  const bool default_mode =
      !no_emit && !benchmark_requested && output_path.empty() &&
      emit_modes == 0;

  if (benchmark_requested && !no_emit && benchmark_iters > 1) {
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
    }
    return exit_code;
  }

  c0::Driver driver;
  bool success = driver.parse_file(filepath);

  if (driver.has_errors()) {
    driver.print_diagnostics(std::cerr);
    if (default_mode) {
      write_default_log(filepath, false, &driver, {}, false, nullptr);
    }
    return 1;
  }

  if (!success) {
    std::cerr << "Parsing failed without specific diagnostics.\n";
    if (default_mode) {
      write_default_log(filepath, false, &driver,
                        {c0::ErrorDiagnostic{
                            c0::ErrorCode::OTH, filepath, {0, 0},
                            "Parsing failed without specific diagnostics."}},
                        false, nullptr);
    }
    return 1;
  }

  c0::TypeChecker type_checker(driver);
  if (!driver.ast() || !type_checker.check(*driver.ast())) {
    driver.print_diagnostics(std::cerr);
    if (default_mode) {
      write_default_log(
          filepath, false, &driver,
          driver.has_errors()
              ? std::vector<c0::ErrorDiagnostic>{}
              : std::vector<c0::ErrorDiagnostic>{c0::ErrorDiagnostic{
                    c0::ErrorCode::SEM, filepath, {0, 0},
                    "Type checking failed."}},
          true, &type_checker);
    }
    return 1;
  }

  if (dump_ast && driver.ast()) {
    driver.ast()->dump(std::cout);
  }
  if (dump_symtab) {
    type_checker.dump_symbol_table(std::cout);
  }
  if (no_emit) {
    return 0;
  }

  const bool run_backend =
      default_mode || emit_tac_flag || emit_llvm_flag || emit_asm_flag ||
      !output_path.empty();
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

  namespace fs = std::filesystem;
  fs::path tac_path;
  fs::path ll_path;
  fs::path binary_path;
  bool tac_ok = true;
  bool ll_ok = true;
  bool binary_ok = true;
  std::vector<c0::ErrorDiagnostic> default_errors;

  if (default_mode) {
    tac_path = fs::path(filepath);
    tac_path.replace_extension(".tac");
    std::ostringstream oss;
    c0::emit_tac(tac, driver.symbols(), oss);
    if (!write_text_file(tac_path.string(), oss.str())) {
      tac_ok = false;
      default_errors.push_back(
          {c0::ErrorCode::TAC, filepath, {0, 0},
           "Failed to write TAC output: " + tac_path.string()});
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

  if (default_mode) {
    ll_path = fs::path(filepath);
    ll_path.replace_extension(".ll");
    if (!write_text_file(ll_path.string(), ll_text)) {
      ll_ok = false;
      default_errors.push_back(
          {c0::ErrorCode::LLVM, filepath, {0, 0},
           "Failed to write LLVM IR output: " + ll_path.string()});
    }
  }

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
    if (default_mode) {
      default_errors.push_back(
          {c0::ErrorCode::LLVM, filepath, {0, 0},
           "Failed to create temporary LLVM IR file."});
      write_default_log(filepath, false, &driver, default_errors,
                        true, &type_checker, &tac);
    }
    return 1;
  }

  if (default_mode) {
    binary_path = fs::path(filepath);
    binary_path.replace_extension("");

    const fs::path rt_base =
        runtime_override.empty() ? fs::path(C0_RUNTIME_DIR)
                                 : fs::path(runtime_override);
    fs::path rt_c =
        fs::is_directory(rt_base) ? (rt_base / "c0_runtime.c") : rt_base;
    if (!fs::exists(rt_c) && runtime_override.empty()) {
      rt_c = fs::path("runtime/c0_runtime.c");
    }
    if (!fs::exists(rt_c)) {
      std::cerr << "Error: Runtime source not found at " << rt_c << "\n";
      default_errors.push_back(
          {c0::ErrorCode::OTH, filepath, {0, 0},
           "Runtime source not found at " + rt_c.string()});
      binary_ok = false;
    } else {
      const fs::path rt_dir = rt_c.parent_path();
      const int rc = run_subprocess(
          {"clang", tmp_ll.path(), rt_c.string(), "-I" + rt_dir.string(),
           "-o", binary_path.string()});
      if (rc != 0) {
        std::cerr << "Error: clang link failed (exit " << rc << ").\n";
        default_errors.push_back(
            {c0::ErrorCode::LLVM, filepath, {0, 0},
             "clang link failed (exit " + std::to_string(rc) + ")."});
        binary_ok = false;
      } else if (!fs::exists(binary_path)) {
        std::cerr << "Error: clang did not create output binary: "
                  << binary_path << "\n";
        default_errors.push_back(
            {c0::ErrorCode::LLVM, filepath, {0, 0},
             "clang did not create output binary: " + binary_path.string()});
        binary_ok = false;
      }
    }

    const bool overall_success =
        tac_ok && ll_ok && binary_ok && default_errors.empty();
    write_default_log(filepath, overall_success, &driver, default_errors,
                      true, &type_checker, &tac);
    return overall_success ? 0 : 1;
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
