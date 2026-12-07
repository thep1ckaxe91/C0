#pragma once

#include "c0/arena.h"
#include "c0/ast.h"
#include "c0/memory/symbol_table.h"
#include "c0/typecheck/type_context.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace c0 {

enum class ErrorCode : uint8_t {
    LEX = 0,
    SYN,
    AST,
    SEM,
    TAC,
    LLVM,
    OPT,
    OTH
};

struct ErrorDiagnostic {
    ErrorCode code{ErrorCode::OTH};
    std::string filename;
    SourceLocation location;
    std::string message;
};

class Driver {
public:
    Driver();
    ~Driver();

    bool parse_file(const std::string& filepath);
    bool parse_string(const std::string& code, const std::string& sourcename = "<input>");

    void report_error(const SourceLocation& loc, const std::string& msg,
                      ErrorCode code = ErrorCode::OTH);
    void report_error(int line, int col, const std::string& msg,
                      ErrorCode code = ErrorCode::OTH);

    bool has_errors() const { return !diagnostics_.empty(); }
    size_t error_count() const { return diagnostics_.size(); }
    const std::vector<ErrorDiagnostic>& diagnostics() const { return diagnostics_; }
    void print_diagnostics(std::ostream& os) const;

    void set_ast(Program* prog) { root_ = prog; }
    Program* ast() const { return root_; }

    Arena& arena() { return arena_; }
    SymbolTable& symbols() { return symbols_; }
    const SymbolTable& symbols() const { return symbols_; }
    TypeContext& type_context() { return type_context_; }
    const TypeContext& type_context() const { return type_context_; }

    // Factory method using custom Arena allocator
    template <typename T, typename... Args>
    T* make_node(Args&&... args) {
        return arena_.create<T>(std::forward<Args>(args)...);
    }

    SymbolId intern_symbol(std::string_view sv) {
        return symbols_.intern(sv);
    }

    const std::string& intern_string(std::string_view s);

    template <typename T>
    std::vector<T>* make_vector() {
        return arena_.create<std::vector<T>>();
    }

    // Type name tracking for typedef
    bool is_type_name(std::string_view name) const;
    void add_type_name(std::string_view name);

    // Lexer state
    int comment_depth{0};
    SourceLocation comment_start_loc;
    std::string current_file{"<input>"};
    int column{1};

private:
    Arena arena_;
    SymbolTable symbols_;
    TypeContext type_context_;
    Program* root_{nullptr};
    std::vector<ErrorDiagnostic> diagnostics_;
    std::vector<const std::string*> interned_strings_;
    std::vector<uint8_t> type_name_flags_;
};

} // namespace c0
