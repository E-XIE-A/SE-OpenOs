import Foundation

@inline(__always)
func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    if !condition() {
        fputs("FAIL: \(message)\n", stderr)
        exit(1)
    }
}

@main
struct CalculatorEngineSmoke {
    static func main() {
        var calc = SECalculatorEngine()
        calc.press("2"); calc.press("+"); calc.press("3"); calc.press("=")
        expect(calc.display == "5", "integer result should not include .0")

        calc.clear()
        calc.press("8"); calc.press("÷"); calc.press("0"); calc.press("=")
        expect(calc.display == "Error", "division by zero should show Error")

        calc.clear()
        calc.press("1"); calc.press("."); calc.press("5"); calc.press("×"); calc.press("2"); calc.press("=")
        expect(calc.display == "3", "decimal multiplication should normalize exact integer result")

        calc.clear()
        calc.press("7"); calc.press("±")
        expect(calc.display == "-7", "sign toggle should negate current value")

        calc.press("C")
        expect(calc.display == "0", "clear should reset display")

        calc.press("1"); calc.press("."); calc.press("2"); calc.press("."); calc.press("3")
        expect(calc.display == "1.23", "duplicate decimal should be ignored")

        calc.press("=")
        expect(calc.display == "1.23", "equals without pending operation should be harmless")

        calc.clear()
        calc.press("1"); calc.press("+"); calc.press("2"); calc.press("+"); calc.press("3"); calc.press("=")
        expect(calc.display == "6", "chained operations should evaluate left-to-right")

        calc.clear()
        calc.press("0"); calc.press("."); calc.press("1"); calc.press("+"); calc.press("0"); calc.press("."); calc.press("2"); calc.press("=")
        expect(calc.display == "0.3", "floating-point display should normalize 0.1 + 0.2")

        calc.clear()
        calc.press("8"); calc.press("÷"); calc.press("0"); calc.press("="); calc.press("4")
        expect(calc.display == "4", "entering a digit after Error should start a new value")

        // Deterministic arithmetic sweep. Every result is produced through the same
        // public key path used by the app UI; expected values are computed independently.
        let operators = ["+", "−", "×", "÷"]
        for index in 1...2_000 {
            let lhs = Double((index * 37) % 997 + 1)
            let rhs = Double((index * 19) % 89 + 1)
            let op = operators[index % operators.count]
            var model = SECalculatorEngine()
            for character in String(Int(lhs)) { model.press(String(character)) }
            model.press(op)
            for character in String(Int(rhs)) { model.press(String(character)) }
            model.press("=")
            let raw: Double
            switch op {
            case "+": raw = lhs + rhs
            case "−": raw = lhs - rhs
            case "×": raw = lhs * rhs
            default: raw = lhs / rhs
            }
            let expected: String
            if raw == 0 { expected = "0" }
            else if raw.rounded(.towardZero) == raw && abs(raw) <= 9_007_199_254_740_991 { expected = String(Int64(raw)) }
            else { expected = String(format: "%.10g", raw) }
            expect(model.display == expected, "arithmetic sweep case \(index) (\(lhs) \(op) \(rhs))")
        }

        print("PASS: 10 named scenarios + 2,000 deterministic arithmetic cases")
    }
}
