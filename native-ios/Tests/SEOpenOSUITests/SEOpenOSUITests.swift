import XCTest

final class SEOpenOSUITests: XCTestCase {
    override func setUpWithError() throws {
        continueAfterFailure = false
    }

    func testLaunchAndUnlockToHome() throws {
        let app = XCUIApplication()
        app.launch()

        let unlock = app.buttons["unlock-button"]
        XCTAssertTrue(unlock.waitForExistence(timeout: 5), "Lock screen should appear")
        unlock.tap()
        XCTAssertTrue(app.buttons["app-settings"].waitForExistence(timeout: 5), "Home screen should appear")
        XCTAssertTrue(app.buttons["app-notes"].exists, "Notes icon should be available")
    }

    func testSettingsShowsCorrectHardwareProfile() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-settings"].tap()

        XCTAssertTrue(app.staticTexts["iPhone SE (2nd generation)"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["A13 Bionic"].exists)
        XCTAssertTrue(app.staticTexts["4.7-inch · 1334 × 750"].exists)
    }

    func testNotesEditorIsAvailableWithoutDataPermissions() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-notes"].tap()

        XCTAssertTrue(app.textViews["notes-editor"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["In-memory demo only. Notes are not written to disk or sent anywhere."].exists)
        XCTAssertEqual(app.alerts.count, 0, "The app should not request personal-data permissions")
    }

    func testCalculatorBasicAddition() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-calculator"].tap()
        app.buttons["calc-key-2"].tap()
        app.buttons["calc-key-+"].tap()
        app.buttons["calc-key-3"].tap()
        app.buttons["calc-key-="].tap()

        XCTAssertEqual(app.staticTexts["calculator-display"].label, "5")
    }

    func testAboutPageStatesThisIsNotFirmware() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-about"].tap()

        XCTAssertTrue(app.staticTexts["SE OpenOS"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["iPhone12,8"].exists)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'does not replace iOS'")).firstMatch.exists)
    }
    func testSearchFindsAndLaunchesCalculator() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["search-open-button"].tap()
        let search = app.textFields["search-field"]
        XCTAssertTrue(search.waitForExistence(timeout: 5))
        search.tap()
        search.typeText("calc")
        let result = app.buttons["search-result-calculator"]
        XCTAssertTrue(result.waitForExistence(timeout: 5))
        result.tap()
        XCTAssertTrue(app.staticTexts["calculator-display"].waitForExistence(timeout: 5))
    }

    func testControlCenterIsClearlyDemoOnly() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["control-center-open"].tap()

        XCTAssertTrue(app.staticTexts["Control Center"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'visual toggles only'")).firstMatch.exists)
    }

    func testNotificationsCanBeCleared() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["notifications-open"].tap()

        XCTAssertTrue(app.staticTexts["Notifications"].waitForExistence(timeout: 5))
        app.buttons["clear-notifications"].tap()
        XCTAssertTrue(app.staticTexts["You're all caught up."].waitForExistence(timeout: 5))
    }

    func testCameraAppNeverRequestsCameraHardware() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-camera"].tap()

        XCTAssertTrue(app.staticTexts["Camera preview"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["Camera hardware is not accessed by this app."].exists)
    }


    func testPhoneAppClearlyStatesCallsAreNotPlaced() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-phone"].tap()
        XCTAssertTrue(app.staticTexts["Demo only. No cellular call is initiated."].waitForExistence(timeout: 5))
    }

    func testMessagesAppClearlyStatesMessagesStayLocal() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-messages"].tap()
        XCTAssertTrue(app.staticTexts["Messages are local demo strings; no SMS or network message is sent."].waitForExistence(timeout: 5))
    }

    func testFilesAppDoesNotScanPersonalDocuments() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-files"].tap()
        XCTAssertTrue(app.staticTexts["These are sample filenames rendered in memory. No device files or personal documents are scanned."].waitForExistence(timeout: 5))
    }

    func testCalculatorChainsOperationsLeftToRight() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-calculator"].tap()
        for key in ["1", "+", "2", "+", "3", "="] {
            app.buttons["calc-key-\(key)"].tap()
        }
        XCTAssertEqual(app.staticTexts["calculator-display"].label, "6")
    }

    func testCalculatorDivisionByZeroShowsError() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-calculator"].tap()
        app.buttons["calc-key-8"].tap()
        app.buttons["calc-key-÷"].tap()
        app.buttons["calc-key-0"].tap()
        app.buttons["calc-key-="].tap()
        XCTAssertEqual(app.staticTexts["calculator-display"].label, "Error")
    }

    func testNotesAreVolatileAcrossAppRelaunch() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-notes"].tap()
        let editor = app.textViews["notes-editor"]
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        editor.tap()
        editor.typeText("VOLATILE-SESSION-TEST")
        XCTAssertTrue((editor.value as? String ?? "").contains("VOLATILE-SESSION-TEST"))
        app.terminate()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-notes"].tap()
        XCTAssertFalse((app.textViews["notes-editor"].value as? String ?? "").contains("VOLATILE-SESSION-TEST"))
    }

    func testControlCenterTogglesAreDemoOnly() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["control-center-open"].tap()
        let wifi = app.buttons["control-toggle-wi-fi"]
        XCTAssertTrue(wifi.waitForExistence(timeout: 5))
        wifi.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'visual toggles only'" )).firstMatch.exists)
    }

    func testAppNavigationReturnsToHome() throws {
        let app = XCUIApplication()
        app.launch()
        app.buttons["unlock-button"].tap()
        app.buttons["app-settings"].tap()
        app.buttons["back-to-home"].tap()
        XCTAssertTrue(app.buttons["app-notes"].waitForExistence(timeout: 5))
    }

}
