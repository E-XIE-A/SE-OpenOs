import XCTest

/// A hand for the whole iPhone. tests/web_on_iphone.py says what to do, over HTTP, one order after the other, and this
/// touches the screen like a person: also what is not in the web page, like Safari's buttons and the home screen.
/// It belongs to no app of its own, and it never runs on a real phone.
final class Hand: XCTestCase {
    private let server = ProcessInfo.processInfo.environment["HAND_SERVER"] ?? "http://localhost:8318/hand/"
    private let phone = XCUIApplication(bundleIdentifier: "com.apple.springboard")

    func testHand() {
        continueAfterFailure = true
        var silence = 0
        while silence < 60 {                        // the other side has gone
            guard let order = call("next", [:]) else { silence += 1; sleep(1); continue }
            silence = 0
            guard let id = order["id"] else { continue }
            let last = order["do"] as? String == "end"
            var answer = last ? [:] : perform(order)
            answer["id"] = id
            call("done", answer)
            if last { return }
        }
    }

    @discardableResult
    private func call(_ what: String, _ body: [String: Any]) -> [String: Any]? {
        var request = URLRequest(url: URL(string: server + what)!, timeoutInterval: 40)
        request.httpMethod = "POST"
        request.httpBody = try? JSONSerialization.data(withJSONObject: body)
        let done = DispatchSemaphore(value: 0)
        var answer: [String: Any]?
        URLSession.shared.dataTask(with: request) { data, _, _ in
            if let data { answer = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] }
            done.signal()
        }.resume()
        done.wait()
        return answer
    }

    private func perform(_ order: [String: Any]) -> [String: Any] {
        let app = XCUIApplication(bundleIdentifier: order["app"] as? String ?? "com.apple.mobilesafari")
        let seconds = order["seconds"] as? Double ?? 0
        func at(_ x: String, _ y: String) -> XCUICoordinate {       // points of the whole screen
            phone.coordinate(withNormalizedOffset: .zero).withOffset(CGVector(dx: order[x] as? Double ?? 0, dy: order[y] as? Double ?? 0))
        }
        switch order["do"] as? String {
        case "tap":
            if seconds > 0.2 { at("x", "y").press(forDuration: seconds) } else { at("x", "y").tap() }
        case "double":
            at("x", "y").doubleTap()
        case "drag":
            let dx = (order["to_x"] as? Double ?? 0) - (order["x"] as? Double ?? 0), dy = (order["to_y"] as? Double ?? 0) - (order["y"] as? Double ?? 0)
            let speed = XCUIGestureVelocity(CGFloat((dx * dx + dy * dy).squareRoot() / max(seconds, 0.05)))
            at("x", "y").press(forDuration: 0.02, thenDragTo: at("to_x", "to_y"), withVelocity: speed, thenHoldForDuration: 0)
        case "home":
            XCUIDevice.shared.press(.home)
        case "front":                                               // starts it, or brings it back
            app.activate()
        case "end app":
            app.terminate()
        case "push", "hold":                                        // the first element with one of these names
            let names = order["names"] as? [String] ?? []
            let end = Date().addingTimeInterval(order["patience"] as? Double ?? 8)
            repeat {
                let wanted = NSPredicate(format: "label IN %@ OR identifier IN %@", names, names)
                let found = app.descendants(matching: .any).matching(wanted).allElementsBoundByIndex.filter { $0.exists && $0.isHittable }
                // A button before its text: the last of several is the innermost one.
                if let element = found.first(where: { [.button, .cell, .icon, .textField, .link].contains($0.elementType) }) ?? found.last {
                    let about = "\(element.elementType.rawValue) \(element.identifier) \(element.label)"
                    if order["do"] as? String == "hold" { element.press(forDuration: max(seconds, 1.2)) } else { element.tap() }
                    return ["found": about]
                }
                usleep(300_000)
            } while Date() < end
            return ["found": ""]
        case "count":
            return ["count": ["keyboards": app.keyboards.count, "menus": app.menuItems.count + app.menus.count, "alerts": app.alerts.count + phone.alerts.count]]
        case "type":
            app.typeText(order["text"] as? String ?? "")
        case "swipe up":
            app.swipeUp()
        case "tree":
            return ["tree": app.debugDescription]
        default:
            return ["error": "unknown order"]
        }
        return [:]
    }
}
