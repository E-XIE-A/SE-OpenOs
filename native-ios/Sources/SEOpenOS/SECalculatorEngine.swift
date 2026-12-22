import Foundation

/// Small deterministic calculator model shared by the native UI and Linux-hosted smoke tests.
/// It has no persistence, device APIs, or external dependencies beyond Foundation.
struct SECalculatorEngine {
    private(set) var display: String = "0"
    private var storedValue: Double?
    private var operation: String?
    private var startsNewEntry = false

    mutating func press(_ key: String) {
        if key == "C" {
            clear()
            return
        }

        if key == "±" {
            guard let value = Double(display), value.isFinite else { return }
            display = format(-value)
            return
        }

        if key == "." || (key.count == 1 && key.first?.isNumber == true) {
            enterDigit(key)
            return
        }

        if ["+", "−", "×", "÷"].contains(key) {
            // Evaluate a pending operation before accepting the next one, matching
            // the left-to-right behavior of a basic handheld calculator.
            if operation != nil && !startsNewEntry {
                evaluate()
            }
            guard let value = Double(display), value.isFinite else { return }
            storedValue = value
            operation = key
            startsNewEntry = true
            return
        }

        if key == "=" {
            evaluate()
        }
    }

    mutating func clear() {
        display = "0"
        storedValue = nil
        operation = nil
        startsNewEntry = false
    }

    private mutating func enterDigit(_ digit: String) {
        if startsNewEntry || display == "Error" {
            display = digit == "." ? "0." : digit
            startsNewEntry = false
            return
        }

        if digit == "." {
            guard !display.contains(".") else { return }
            display += "."
        } else {
            display = display == "0" ? digit : display + digit
        }
    }

    private mutating func evaluate() {
        guard let lhs = storedValue,
              let rhs = Double(display),
              let operation else { return }

        let result: Double
        switch operation {
        case "+": result = lhs + rhs
        case "−": result = lhs - rhs
        case "×": result = lhs * rhs
        case "÷": result = rhs == 0 ? .nan : lhs / rhs
        default: return
        }

        display = result.isFinite ? format(result) : "Error"
        storedValue = nil
        self.operation = nil
        startsNewEntry = true
    }

    private func format(_ value: Double) -> String {
        guard value != 0 else { return "0" }
        if value.rounded(.towardZero) == value,
           abs(value) <= 9_007_199_254_740_991 {
            return String(Int64(value))
        }
        return String(format: "%.10g", value)
    }
}
