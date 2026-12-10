#ifndef MATHPARSER_HPP
#define MATHPARSER_HPP

// ============================================================================
// MathParser
//
// A small expression parser + evaluator, split into three parts so that the
// same parsed expression can be evaluated many times without re-parsing:
//
//   1. MathParser::State    - variables, functions and constants.
//   2. MathParser::parse()  - turns a string into an Expr tree (compile step).
//   3. MathParser::run()    - evaluates an Expr tree against a State.
//
// Example:
//
//   MathParser::State state = MathParser::setup();
//   std::shared_ptr<MathParser::Expr> expr = MathParser::parse("x^2 + sin(x)");
//
//   for (double x = -10; x <= 10; x += 0.1) {   // graphing-style loop
//       state.set("x", x);
//       double y = MathParser::run(expr, state);
//   }
// ============================================================================

#include <unordered_map>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <cmath>
#include <iostream>

class MathParser {
public:
	// ----------------------------------------------------------------------------
	// Result of an evaluation
	// ----------------------------------------------------------------------------
	struct Result {
		bool worked = false;
		double value = 0.0;
		std::string error_msg;
	};

	// ----------------------------------------------------------------------------
	// State: everything a run can see and (via assignments) change.
	// ----------------------------------------------------------------------------
	class State {
	public:
		// Variables / constants.
		void set(const std::string& name, double value) { vars_[name] = value; }
		bool getVar(const std::string& name, double& out) const {
			auto it = vars_.find(name);
			if (it == vars_.end()) return false;
			out = it->second;
			return true;
		}

		// Custom single-argument functions (in addition to the built-ins).
		void setFunction(const std::string& name, std::function<double(double)> fn) {
			functions_[name] = fn;
		}
		bool getFunction(const std::string& name, std::function<double(double)>& out) const {
			auto it = functions_.find(name);
			if (it == functions_.end()) return false;
			out = it->second;
			return true;
		}

	private:
		std::unordered_map<std::string, double> vars_;
		std::unordered_map<std::string, std::function<double(double)>> functions_;

		template <typename T>
		friend class Expr;
	};

	// ----------------------------------------------------------------------------
	// Expression AST
	// ----------------------------------------------------------------------------
	// Every node knows how to evaluate itself against a State. Variables and
	// functions are looked up in the State at *run* time, so a parsed expression
	// can be re-run after changing the state, and stays valid if new variables
	// or functions are added later.
	//
	// Assignments ("y = 3", including nested ones like "a = cos(b = 12)") are
	// buffered into ctx.pending during evaluation and only copied into the
	// State once the whole expression succeeded, so a failed run never leaves
	// half-updated variables behind.
	struct EvalContext {
		const State* state = nullptr;
		std::unordered_map<std::string, double> pending;
		std::string error;

		bool fail(const std::string& msg) {
			if (error.empty()) error = msg;
			return false;
		}
	};

	class Expr {
	public:
		virtual ~Expr() {}
		virtual double evaluate(EvalContext& ctx) const = 0;
	};

private:
	// ---- Numeric leaf ----
	struct NumberExpr : Expr {
		double value;
		NumberExpr(double v) : value(v) {}
		double evaluate(EvalContext&) const override { return value; }
	};

	// ---- Variable lookup ----
	struct VarExpr : Expr {
		std::string name;
		VarExpr(std::string n) : name(std::move(n)) {}
		double evaluate(EvalContext& ctx) const override {
			auto pending = ctx.pending.find(name);
			if (pending != ctx.pending.end()) return pending->second;

			double v;
			if (!ctx.state->getVar(name, v)) {
				ctx.fail("unknown variable: '" + name + "'");
				return 0.0;
			}
			return v;
		}
	};

	// ---- Prefix op: unary +/- ----
	struct UnaryExpr : Expr {
		char op; // '+' or '-'
		std::shared_ptr<Expr> operand;
		UnaryExpr(char o, std::shared_ptr<Expr> e) : op(o), operand(std::move(e)) {}
		double evaluate(EvalContext& ctx) const override {
			double v = operand->evaluate(ctx);
			return op == '-' ? -v : v;
		}
	};

	// ---- Postfix op: factorial ----
	struct FactorialExpr : Expr {
		std::shared_ptr<Expr> operand;
		FactorialExpr(std::shared_ptr<Expr> e) : operand(std::move(e)) {}
		double evaluate(EvalContext& ctx) const override {
			double v = operand->evaluate(ctx);
			return std::tgamma(v + 1.0);
		}
	};

	// ---- Binary op ----
	struct BinaryExpr : Expr {
		char op; // '+', '-', '*', '/', '%', '^'
		std::shared_ptr<Expr> left, right;
		BinaryExpr(char o, std::shared_ptr<Expr> l, std::shared_ptr<Expr> r)
			: op(o), left(std::move(l)), right(std::move(r)) {}
		double evaluate(EvalContext& ctx) const override {
			double a = left->evaluate(ctx);
			double b = right->evaluate(ctx);

			switch (op) {
				case '+': return a + b;
				case '-': return a - b;
				case '*': return a * b;
				case '/':
					if (b == 0) { ctx.fail("division by zero"); return 0.0; }
					return a / b;
				case '%':
					if (b == 0) { ctx.fail("modulo by zero"); return 0.0; }
					return std::fmod(a, b);
				case '^': return std::pow(a, b);
			}
			ctx.fail("unknown operator");
			return 0.0;
		}
	};

	// ---- Function call: name(arg) ----
	struct CallExpr : Expr {
		std::string name;
		std::shared_ptr<Expr> arg;
		CallExpr(std::string n, std::shared_ptr<Expr> a) : name(std::move(n)), arg(std::move(a)) {}
		double evaluate(EvalContext& ctx) const override {
			double v = arg->evaluate(ctx);

			std::function<double(double)> fn;
			if (!ctx.state->getFunction(name, fn)) {
				ctx.fail("unknown function: '" + name + "'");
				return 0.0;
			}
			return fn(v);
		}
	};

	// ---- Assignment: target = value (usable as a sub-expression) ----
	struct AssignExpr : Expr {
		std::string name;
		std::shared_ptr<Expr> value;
		AssignExpr(std::string n, std::shared_ptr<Expr> v) : name(std::move(n)), value(std::move(v)) {}
		double evaluate(EvalContext& ctx) const override {
			double v = value->evaluate(ctx);
			ctx.pending[name] = v; // committed only if the whole run succeeds
			return v;
		}
	};

	// ----------------------------------------------------------------------------
	// Parser: string -> Expr tree. Grammar (lowest to highest precedence):
	//
	//   assignment : identifier '=' assignment
	//                | conditional
	//   conditional: sum
	//   sum        : product (('+' | '-') product)*
	//   product    : unary (('*' | '/' | '%') unary)*
	//   unary      : ('+' | '-') unary | power
	//   power      : postfix ('^' unary)?      (right-associative)
	//   postfix    : primary ('!')*
	//   primary    : number | identifier | function '(' assignment ')'
	//                | '(' assignment ')' | identifier '=' assignment
	// ----------------------------------------------------------------------------
	struct Parser {
		const std::string& text;
		size_t pos = 0;

		explicit Parser(const std::string& t) : text(t) {}

		void skipSpace() {
			while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) pos++;
		}

		bool atEnd() {
			skipSpace();
			return pos >= text.size();
		}

		bool peek(char c) {
			skipSpace();
			return pos < text.size() && text[pos] == c;
		}

		bool consume(char c) {
			if (!peek(c)) return false;
			pos++;
			return true;
		}

		bool isAlphanumStart(char c) {
			return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		}

		bool isAlphanum(char c) {
			return isAlphanumStart(c) || (c >= '0' && c <= '9');
		}

		std::shared_ptr<Expr> parseAssignment() {
			// target = ... (only when a plain identifier is followed by '=')
			if (peekAlphanumRunIsAssignmentTarget()) {
				std::string name = readIdentifier();
				consume('='); // guaranteed to be there by the lookahead
				auto value = parseAssignment();
				if (!value) return nullptr;
				return std::make_shared<AssignExpr>(name, value);
			}
			return parseSum();
		}

		// Look ahead: is the identifier at pos followed (possibly after spaces) by '='?
		bool peekAlphanumRunIsAssignmentTarget() {
			size_t save = pos;
			skipSpace();
			if (pos >= text.size() || !isAlphanumStart(text[pos])) { pos = save; return false; }

			size_t scan = pos;
			while (scan < text.size() && isAlphanum(text[scan])) scan++;

			size_t after = scan;
			while (after < text.size() && (text[after] == ' ' || text[after] == '\t')) after++;

			bool isTarget = after < text.size() && text[after] == '=';
			pos = save;
			return isTarget;
		}

		std::string readIdentifier() {
			skipSpace();
			size_t start = pos;
			while (pos < text.size() && isAlphanum(text[pos])) pos++;
			return text.substr(start, pos - start);
		}

		bool readNumber(double& out) {
			skipSpace();
			size_t start = pos;
			bool digit = false;
			while (pos < text.size() && ((text[pos] >= '0' && text[pos] <= '9') || text[pos] == '.')) {
				if (text[pos] != '.') digit = true;
				pos++;
			}
			if (!digit) { pos = start; return false; }

			try {
				out = std::stod(text.substr(start, pos - start));
			} catch (const std::exception&) {
				pos = start;
				return false;
			}
			return true;
		}

		std::shared_ptr<Expr> parseSum() {
			auto left = parseProduct();
			if (!left) return nullptr;

			while (peek('+') || peek('-')) {
				char op = text[pos++];
				auto right = parseProduct();
				if (!right) return nullptr;
				left = std::make_shared<BinaryExpr>(op, left, right);
			}
			return left;
		}

		std::shared_ptr<Expr> parseProduct() {
			auto left = parseUnary();
			if (!left) return nullptr;

			while (peek('*') || peek('/') || peek('%')) {
				char op = text[pos++];
				auto right = parseUnary();
				if (!right) return nullptr;
				left = std::make_shared<BinaryExpr>(op, left, right);
			}
			return left;
		}

		std::shared_ptr<Expr> parseUnary() {
			if (peek('+')) { pos++; auto e = parseUnary(); return e ? std::make_shared<UnaryExpr>('+', e) : nullptr; }
			if (peek('-')) { pos++; auto e = parseUnary(); return e ? std::make_shared<UnaryExpr>('-', e) : nullptr; }
			return parsePower();
		}

		std::shared_ptr<Expr> parsePower() {
			auto left = parsePostfix();
			if (!left) return nullptr;

			if (peek('^')) {
				pos++;
				auto right = parseUnary(); // right-associative, allows 2 ^ -3
				if (!right) return nullptr;
				return std::make_shared<BinaryExpr>('^', left, right);
			}
			return left;
		}

		std::shared_ptr<Expr> parsePostfix() {
			auto e = parsePrimary();
			if (!e) return nullptr;

			while (peek('!')) {
				pos++;
				e = std::make_shared<FactorialExpr>(e);
			}
			return e;
		}

		std::shared_ptr<Expr> parsePrimary() {
			skipSpace();

			if (atEnd()) return nullptr;

			// ( ... )
			if (peek('(')) {
				pos++;
				auto inner = parseAssignment();
				if (!inner) return nullptr;
				if (!consume(')')) return nullptr;
				return inner;
			}

			// number
			double num;
			if (readNumber(num)) {
				return std::make_shared<NumberExpr>(num);
			}

			// identifier, possibly a function call
			if (pos < text.size() && isAlphanumStart(text[pos])) {
				std::string name = readIdentifier();
				skipSpace();
				if (peek('(')) {
					pos++;
					auto arg = parseAssignment();
					if (!arg) return nullptr;
					if (!consume(')')) return nullptr;
					return std::make_shared<CallExpr>(name, arg);
				}
				return std::make_shared<VarExpr>(name);
			}

			return nullptr; // unknown character / malformed expression
		}
	};

public:
	// ----------------------------------------------------------------------------
	// setup(): a fresh State pre-loaded with constants and built-in functions.
	// ----------------------------------------------------------------------------
	static State setup() {
		State dict;

		// ---- Mathematical constants ----
		const double PI_VAR  = 3.14159265358979323;
		const double E_VAR   = 2.71828182845904523;

		dict.set("pi",      PI_VAR);
		dict.set("e",       E_VAR);
		dict.set("phi",     1.6180339887498948482045868343656381177203091798057628621354486227);
		dict.set("tau",     2.0 * PI_VAR);
		dict.set("sqrt2",   std::sqrt(2));
		dict.set("sqrt1_2", std::sqrt(1/2));
		dict.set("ln2",     std::log(2));
		dict.set("ln10",    std::log(10));
		dict.set("euler_gamma", 0.5772156649015328606065120900824024310421593359399235988057672348);

		// ---- Physics constants (SI units) ----
		dict.set("c",        299792458.0);             // speed of light in vacuum, m/s (exact)
		dict.set("G",        6.67430e-11);              // gravitational constant, m^3 kg^-1 s^-2
		dict.set("g",        9.80665);                  // standard gravity, m/s^2 (exact, defined)
		dict.set("h",        6.62607015e-34);           // Planck constant, J*s (exact)
		dict.set("hbar",     1.054571817e-34);          // reduced Planck constant, J*s
		dict.set("e_charge", 1.602176634e-19);          // elementary charge, C (exact)
		dict.set("k_B",      1.380649e-23);             // Boltzmann constant, J/K (exact)
		dict.set("N_A",      6.02214076e23);            // Avogadro constant, mol^-1 (exact)
		dict.set("R",        8.31446261815324);         // molar gas constant, J/(mol*K)
		dict.set("sigma_SB", 5.670374419e-8);           // Stefan-Boltzmann constant, W/(m^2*K^4)
		dict.set("epsilon0", 8.8541878128e-12);         // vacuum permittivity, F/m
		dict.set("mu0",      1.25663706212e-6);         // vacuum permeability, N/A^2
		dict.set("m_e",      9.1093837015e-31);         // electron mass, kg
		dict.set("m_p",      1.67262192369e-27);        // proton mass, kg
		dict.set("m_n",      1.67492749804e-27);        // neutron mass, kg
		dict.set("u",        1.66053906660e-27);        // atomic mass unit, kg
		dict.set("atm",      101325.0);                 // standard atmosphere, Pa (exact)
		dict.set("au",       1.495978707e11);           // astronomical unit, m
		dict.set("ly",       9.4607304725808e15);       // light year, m
		dict.set("parsec",   3.0856775814913673e16);    // parsec, m

		// ---- Trig ----
		dict.setFunction("cos", [](double a){ return std::cos(a); });
		dict.setFunction("sin", [](double a){ return std::sin(a); });
		dict.setFunction("tan", [](double a){ return std::tan(a); });

		dict.setFunction("acos", [](double a){ return std::acos(a); });
		dict.setFunction("asin", [](double a){ return std::asin(a); });
		dict.setFunction("atan", [](double a){ return std::atan(a); });

		dict.setFunction("cosh", [](double a){ return std::cosh(a); });
		dict.setFunction("sinh", [](double a){ return std::sinh(a); });
		dict.setFunction("tanh", [](double a){ return std::tanh(a); });

		dict.setFunction("acosh", [](double a){ return std::acosh(a); });
		dict.setFunction("asinh", [](double a){ return std::asinh(a); });
		dict.setFunction("atanh", [](double a){ return std::atanh(a); });

		dict.setFunction("sec",  [](double a){ return 1.0/std::cos(a); });
		dict.setFunction("csc",  [](double a){ return 1.0/std::sin(a); });
		dict.setFunction("cot",  [](double a){ return 1.0/std::tan(a); });

		dict.setFunction("asec", [](double a){ return std::acos(1.0/a); });
		dict.setFunction("acsc", [](double a){ return std::asin(1.0/a); });
		dict.setFunction("acot", [](double a){ return std::atan(1.0/a); });

		dict.setFunction("sech", [](double a){ return 1.0/std::cosh(a); });
		dict.setFunction("csch", [](double a){ return 1.0/std::sinh(a); });
		dict.setFunction("coth", [](double a){ return 1.0/std::tanh(a); });

		dict.setFunction("asech", [](double a){ return std::acosh(1.0/a); });
		dict.setFunction("acsch", [](double a){ return std::asinh(1.0/a); });
		dict.setFunction("acoth", [](double a){ return std::atanh(1.0/a); });

		// ---- Exponential / logarithmic ----
		dict.setFunction("exp",   [](double a){ return std::exp(a); });
		dict.setFunction("exp2",  [](double a){ return std::exp2(a); });
		dict.setFunction("expm1", [](double a){ return std::expm1(a); });
		dict.setFunction("ln",    [](double a){ return std::log(a); });
		dict.setFunction("log",   [](double a){ return std::log(a); });
		dict.setFunction("log10", [](double a){ return std::log10(a); });
		dict.setFunction("log2",  [](double a){ return std::log2(a); });
		dict.setFunction("log1p", [](double a){ return std::log1p(a); });

		// ---- Powers / roots ----
		dict.setFunction("sqrt", [](double a){ return std::sqrt(a); });
		dict.setFunction("cbrt", [](double a){ return std::cbrt(a); });

		// ---- Rounding / sign ----
		dict.setFunction("abs",   [](double a){ return std::fabs(a); });
		dict.setFunction("floor", [](double a){ return std::floor(a); });
		dict.setFunction("ceil",  [](double a){ return std::ceil(a); });
		dict.setFunction("round", [](double a){ return std::round(a); });
		dict.setFunction("trunc", [](double a){ return std::trunc(a); });
		dict.setFunction("sign",  [](double a){ return (a > 0) - (a < 0); });

		// ---- Angle conversion ----
		dict.setFunction("deg", [PI_VAR](double a){ return a * 180.0 / PI_VAR; }); // radians -> degrees
		dict.setFunction("rad", [PI_VAR](double a){ return a * PI_VAR / 180.0; }); // degrees -> radians

		// ---- Special functions ----
		dict.setFunction("gamma",  [](double a){ return std::tgamma(a); });
		dict.setFunction("lgamma", [](double a){ return std::lgamma(a); });
		dict.setFunction("erf",    [](double a){ return std::erf(a); });
		dict.setFunction("erfc",   [](double a){ return std::erfc(a); });

		return dict;
	}

	// ----------------------------------------------------------------------------
	// parse(): compile a string into an Expr tree. Returns nullptr if the
	// string is not a valid expression. No State is needed here; variables and
	// functions are resolved when the Expr is run.
	// ----------------------------------------------------------------------------
	static std::shared_ptr<Expr> parse(const std::string& text) {
		if (text.empty()) return nullptr;

		Parser p(text);
		auto expr = p.parseAssignment();
		if (!expr) return nullptr;
		if (!p.atEnd()) return nullptr; // trailing garbage
		return expr;
	}

	// ----------------------------------------------------------------------------
	// run(): evaluate an already-parsed Expr against a State.
	// ----------------------------------------------------------------------------
	static Result run(const std::shared_ptr<Expr>& expr, State& state) {
		Result result;

		if (!expr) {
			result.error_msg = "null expression (did parse() fail?)";
			return result;
		}

		EvalContext ctx;
		ctx.state = &state;

		result.value = expr->evaluate(ctx);

		if (!ctx.error.empty()) {
			result.worked = false;
			result.error_msg = ctx.error;
			return result; // nothing was committed: state is untouched
		}

		// Commit all assignments made during this run.
		for (auto& kv : ctx.pending) {
			state.set(kv.first, kv.second);
		}

		result.worked = true;
		return result;
	}

	// ----------------------------------------------------------------------------
	// Convenience: one-shot parse + run (re-parses every call; use parse() once
	// + run() many times for loops, graphing, etc.).
	// ----------------------------------------------------------------------------
	static Result evaluate(const std::string& text, State& state) {
		auto expr = parse(text);
		if (!expr) {
			Result result;
			result.worked = false;
			result.error_msg = "invalid expression";
			return result;
		}
		return run(expr, state);
	}
};

#endif // MATHPARSER_HPP