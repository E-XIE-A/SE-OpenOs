import SwiftUI
import UIKit

private struct SEApp: Identifiable {
    let id: String
    let name: String
    let symbol: String
    let color: Color
}

struct SEOpenOSRootView: View {
    @State private var unlocked = false
    @State private var currentApp: String? = nil
    @State private var showControlCenter = false
    @State private var showNotifications = false
    @State private var showSearch = false
    @State private var searchQuery = ""
    @State private var wallpaper = 0
    @State private var wifi = true
    @State private var bluetooth = false
    @State private var airplane = false
    @State private var focus = false
    @State private var brightness = 0.8
    @State private var volume = 0.6
    @State private var notes = "Welcome to SE OpenOS!\n\nThis is a private, local demo notebook."
    @State private var dialNumber = ""
    @State private var messageDraft = ""
    @State private var messages = ["Maya: Welcome to SE OpenOS 👋", "You: Exploring the new interface."]
    @State private var calculator = SECalculatorEngine()
    @State private var musicPlaying = false
    @State private var demoPhotos = 0
    @State private var notifications = [
        "Welcome to SE OpenOS Alpha 4.0.",
        "Device profile: iPhone SE (2nd generation), 2020."
    ]

    private let apps: [SEApp] = [
        .init(id: "phone", name: "Phone", symbol: "phone.fill", color: .green),
        .init(id: "messages", name: "Messages", symbol: "message.fill", color: .green),
        .init(id: "browser", name: "Browser", symbol: "safari.fill", color: .blue),
        .init(id: "music", name: "Music", symbol: "music.note", color: .pink),
        .init(id: "photos", name: "Photos", symbol: "photo.on.rectangle.angled", color: .purple),
        .init(id: "camera", name: "Camera", symbol: "camera.fill", color: .gray),
        .init(id: "settings", name: "Settings", symbol: "gearshape.fill", color: .gray),
        .init(id: "files", name: "Files", symbol: "folder.fill", color: .blue),
        .init(id: "notes", name: "Notes", symbol: "note.text", color: .yellow),
        .init(id: "calendar", name: "Calendar", symbol: "calendar", color: .red),
        .init(id: "clock", name: "Clock", symbol: "clock.fill", color: .orange),
        .init(id: "store", name: "App Catalog", symbol: "square.grid.2x2.fill", color: .indigo),
        .init(id: "calculator", name: "Calculator", symbol: "calculator.fill", color: .orange),
        .init(id: "weather", name: "Weather", symbol: "cloud.sun.fill", color: .cyan),
        .init(id: "contacts", name: "Contacts", symbol: "person.crop.circle.fill", color: .teal),
        .init(id: "about", name: "About", symbol: "info.circle.fill", color: .cyan)
    ]

    private var wallpaperColors: [Color] {
        switch wallpaper {
        case 1: return [Color(red: 0.42, green: 0.25, blue: 0.58), Color(red: 0.08, green: 0.07, blue: 0.18)]
        case 2: return [Color(red: 0.16, green: 0.49, blue: 0.41), Color(red: 0.03, green: 0.12, blue: 0.14)]
        default: return [Color(red: 0.10, green: 0.43, blue: 0.62), Color(red: 0.025, green: 0.05, blue: 0.13)]
        }
    }

    var body: some View {
        GeometryReader { proxy in
            ZStack {
                LinearGradient(colors: wallpaperColors, startPoint: .topTrailing, endPoint: .bottomLeading)
                    .overlay(alignment: .topTrailing) {
                        Circle().stroke(.white.opacity(0.12), lineWidth: 1)
                            .frame(width: proxy.size.width * 0.72)
                            .overlay(Circle().stroke(.white.opacity(0.08), lineWidth: 1).padding(28))
                            .blur(radius: 0)
                            .offset(x: proxy.size.width * 0.28, y: proxy.size.height * 0.20)
                    }
                    .ignoresSafeArea()

                VStack(spacing: 0) {
                    statusBar
                    if !unlocked {
                        lockScreen
                    } else if let currentApp {
                        appScreen(currentApp)
                    } else {
                        homeScreen
                    }
                }

                if showControlCenter { controlCenter.transition(.move(edge: .top).combined(with: .opacity)) }
                if showNotifications { notificationCenter.transition(.move(edge: .top).combined(with: .opacity)) }
                if showSearch { searchPanel.transition(.opacity) }
            }
            .frame(width: proxy.size.width, height: proxy.size.height)
            .clipped()
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 25)
                    .onEnded { value in
                        if value.startLocation.y < 55 && value.translation.height > 60 {
                            showControlCenter = true
                            showNotifications = false
                            showSearch = false
                        } else if value.translation.height < -80 && !unlocked {
                            unlock()
                        }
                    }
            )
        }
        .ignoresSafeArea()
        .statusBarHidden(true)
    }

    private var statusBar: some View {
        HStack {
            TimelineView(.periodic(from: .now, by: 15)) { context in
                Text(context.date.formatted(date: .omitted, time: .shortened))
                    .font(.system(size: 12, weight: .semibold, design: .rounded))
            }
            Spacer()
            Button { showNotifications = true; showControlCenter = false } label: {
                Image(systemName: "bell.badge.fill")
            }
            .accessibilityLabel("Notifications")
            .accessibilityIdentifier("notifications-open")
            Button { showControlCenter = true; showNotifications = false } label: {
                Image(systemName: "slider.horizontal.3")
            }
            .accessibilityLabel("Control Center")
            .accessibilityIdentifier("control-center-open")
            Image(systemName: "wifi")
            Image(systemName: "battery.75percent")
        }
        .font(.system(size: 11, weight: .semibold))
        .foregroundStyle(.white)
        .padding(.horizontal, 18)
        .padding(.top, 10)
        .padding(.bottom, 7)
        .background(.black.opacity(0.08))
    }

    private var lockScreen: some View {
        VStack(spacing: 8) {
            Spacer().frame(height: 34)
            Text(Date.now.formatted(.dateTime.weekday(.wide).month(.wide).day()))
                .font(.system(size: 14, weight: .medium))
                .foregroundStyle(.white.opacity(0.9))
            TimelineView(.periodic(from: .now, by: 15)) { context in
                Text(context.date.formatted(date: .omitted, time: .shortened))
                    .font(.system(size: 66, weight: .ultraLight, design: .rounded))
                    .minimumScaleFactor(0.7)
                    .lineLimit(1)
            }
            Text("SE OPENOS")
                .font(.system(size: 10, weight: .bold, design: .rounded))
                .tracking(3)
                .foregroundStyle(.white.opacity(0.8))
            Spacer()
            VStack(spacing: 8) {
                Image(systemName: "touchid")
                    .font(.system(size: 28))
                Text("Touch ID-style unlock preview")
                    .font(.system(size: 12))
                Button(action: unlock) {
                    Label("Swipe up to unlock", systemImage: "chevron.up")
                        .font(.system(size: 13, weight: .semibold))
                        .padding(.horizontal, 20).padding(.vertical, 11)
                        .background(.ultraThinMaterial, in: Capsule())
                        .overlay(Capsule().stroke(.white.opacity(0.35), lineWidth: 1))
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("unlock-button")
            }
            .foregroundStyle(.white)
            .padding(.bottom, 26)
        }
        .padding(.horizontal, 18)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .foregroundStyle(.white)
    }

    private var homeScreen: some View {
        VStack(spacing: 0) {
            HStack {
                VStack(alignment: .leading, spacing: 4) {
                    Text(Date.now.formatted(.dateTime.weekday(.wide).month(.wide).day()).uppercased())
                        .font(.system(size: 9, weight: .bold)).tracking(0.7)
                    Text("Good to see you")
                        .font(.system(size: 23, weight: .bold, design: .rounded))
                    Text("SE OpenOS · Alpha 4.0 · A13 profile")
                        .font(.system(size: 10)).foregroundStyle(.white.opacity(0.76))
                }
                Spacer()
                Image(systemName: "sun.max.fill")
                    .font(.system(size: 26)).foregroundStyle(.yellow)
            }
            .padding(14)
            .background(.white.opacity(0.14), in: RoundedRectangle(cornerRadius: 18))
            .overlay(RoundedRectangle(cornerRadius: 18).stroke(.white.opacity(0.22), lineWidth: 1))
            .padding(.horizontal, 12).padding(.top, 15).padding(.bottom, 10)

            Button { showSearch = true; searchQuery = "" } label: {
                Label("Search apps", systemImage: "magnifyingglass")
                    .font(.system(size: 12, weight: .medium))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 12).padding(.vertical, 10)
                    .background(.white.opacity(0.15), in: Capsule())
                    .overlay(Capsule().stroke(.white.opacity(0.2), lineWidth: 1))
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("search-open-button")
            .padding(.horizontal, 13).padding(.bottom, 15)

            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 5), count: 4), spacing: 18) {
                ForEach(apps.filter { !["phone", "messages", "browser", "music"].contains($0.id) }) { app in
                    appIcon(app)
                }
            }
            .padding(.horizontal, 8)

            Spacer(minLength: 8)
            HStack(spacing: 5) {
                ForEach(apps.filter { ["phone", "messages", "browser", "music"].contains($0.id) }) { app in
                    appIcon(app)
                }
            }
            .padding(.horizontal, 7).padding(.vertical, 9)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 20))
            .overlay(RoundedRectangle(cornerRadius: 20).stroke(.white.opacity(0.25), lineWidth: 1))
            .padding(.horizontal, 10).padding(.bottom, 12)
        }
        .foregroundStyle(.white)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private func appIcon(_ app: SEApp) -> some View {
        Button { currentApp = app.id } label: {
            VStack(spacing: 5) {
                RoundedRectangle(cornerRadius: 14)
                    .fill(LinearGradient(colors: [app.color.opacity(0.98), app.color.opacity(0.62)], startPoint: .topLeading, endPoint: .bottomTrailing))
                    .frame(width: 47, height: 47)
                    .overlay(Image(systemName: app.symbol).font(.system(size: 22, weight: .semibold)).foregroundStyle(.white))
                    .overlay(RoundedRectangle(cornerRadius: 14).stroke(.white.opacity(0.28), lineWidth: 1))
                    .shadow(color: .black.opacity(0.23), radius: 5, y: 3)
                Text(app.name).font(.system(size: 9, weight: .medium)).lineLimit(1)
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("app-\(app.id)")
    }

    private func appScreen(_ id: String) -> some View {
        VStack(spacing: 0) {
            HStack {
                Button { currentApp = nil } label: { Label("Home", systemImage: "chevron.left").font(.system(size: 13, weight: .semibold)) }
                    .accessibilityIdentifier("back-to-home")
                Spacer()
                Text(apps.first(where: { $0.id == id })?.name ?? "SE OpenOS")
                    .font(.system(size: 16, weight: .bold))
                    .accessibilityIdentifier("app-title")
                Spacer()
                Image(systemName: "circle.grid.2x2.fill").foregroundStyle(.cyan)
            }
            .foregroundStyle(.primary)
            .padding(.horizontal, 14).padding(.top, 12).padding(.bottom, 12)
            .background(Color(uiColor: .secondarySystemBackground))
            Group {
                switch id {
                case "settings": settingsPage
                case "notes": notesPage
                case "calculator": calculatorPage
                case "about": aboutPage
                case "phone": phonePage
                case "messages": messagesPage
                case "camera": cameraPage
                case "photos": photosPage
                case "files": filesPage
                case "calendar": calendarPage
                case "clock": clockPage
                case "weather": weatherPage
                case "contacts": contactsPage
                case "music": musicPage
                case "browser": browserPage
                case "store": storePage
                default: aboutPage
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color(uiColor: .systemGroupedBackground))
        }
        .background(Color(uiColor: .systemGroupedBackground))
        .foregroundStyle(.primary)
    }

    private var settingsPage: some View {
        List {
            Section("Device profile") {
                detailRow("Model", "iPhone SE (2nd generation)")
                detailRow("Chip", "A13 Bionic")
                detailRow("Display", "4.7-inch · 1334 × 750")
                detailRow("Development target", "iOS 16.5 · arm64e")
            }
            Section("Personalization") {
                Picker("Wallpaper", selection: $wallpaper) {
                    Text("Ocean").tag(0); Text("Violet").tag(1); Text("Forest").tag(2)
                }
            }
            Section("Connectivity preview") {
                Toggle("Wi-Fi (demo)", isOn: $wifi)
                Toggle("Bluetooth (demo)", isOn: $bluetooth)
                Toggle("Airplane mode (demo)", isOn: $airplane)
                Toggle("Focus (demo)", isOn: $focus)
            }
            Section("Privacy") {
                Text("This app does not request access to photos, messages, contacts, location, microphone, or camera. Demo content stays in memory while the app is open.")
                    .font(.footnote).foregroundStyle(.secondary)
            }
        }
        .listStyle(.insetGrouped)
    }

    private var notesPage: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Session notes").font(.headline)
            TextEditor(text: $notes)
                .accessibilityIdentifier("notes-editor")
                .scrollContentBackground(.hidden)
                .padding(8)
                .background(.background, in: RoundedRectangle(cornerRadius: 12))
            Text("In-memory demo only. Notes are not written to disk or sent anywhere.")
                .font(.caption).foregroundStyle(.secondary)
        }.padding(14)
    }

    private var calculatorPage: some View {
        VStack(spacing: 12) {
            Text(calculator.display).font(.system(size: 34, weight: .light, design: .rounded)).frame(maxWidth: .infinity, alignment: .trailing).padding(16).background(.background, in: RoundedRectangle(cornerRadius: 14)).accessibilityIdentifier("calculator-display")
            let keys = ["C", "÷", "×", "7", "8", "9", "−", "4", "5", "6", "+", "1", "2", "3", "=", "0", ".", "±"]
            LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 4), spacing: 9) {
                ForEach(keys, id: \.self) { key in
                    Button(key) { calculator.press(key) }
                        .accessibilityIdentifier("calc-key-\(key)")
                        .font(.system(size: 19, weight: .semibold))
                        .frame(maxWidth: .infinity, minHeight: 50)
                        .background(key == "=" ? Color.blue : Color(uiColor: .secondarySystemBackground), in: RoundedRectangle(cornerRadius: 12))
                        .foregroundStyle(key == "=" ? .white : .primary)
                }
            }
            Spacer()
        }.padding(14)
    }

    private var aboutPage: some View {
        ScrollView {
            VStack(spacing: 14) {
                Image(systemName: "circle.hexagongrid.fill").font(.system(size: 45)).foregroundStyle(.cyan)
                Text("SE OpenOS").font(.system(size: 25, weight: .bold, design: .rounded))
                Text("Alpha 4.0 · Native app shell").foregroundStyle(.secondary)
                GroupBox("Target hardware") {
                    VStack(alignment: .leading, spacing: 7) {
                        detailRow("Device", "iPhone SE 2 (2020)")
                        detailRow("Identifier", "iPhone12,8")
                        detailRow("Processor", "A13 Bionic")
                        detailRow("Architecture", "arm64e device / arm64 app")
                        detailRow("Firmware", "iOS 16.5 target")
                    }
                }
                GroupBox("Project status") {
                    Text("This is a native, full-screen app shell. It does not replace iOS, SpringBoard, the real lock screen, the system Control Center, the kernel, or Apple's secure boot chain.")
                        .font(.footnote).foregroundStyle(.secondary)
                }
            }.padding(18)
        }
    }

    private var phonePage: some View {
        VStack(spacing: 16) {
            Spacer()
            Text(dialNumber.isEmpty ? "Enter number" : dialNumber).font(.system(size: 28, weight: .light, design: .rounded)).lineLimit(1)
            LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 3), spacing: 12) {
                ForEach(["1","2","3","4","5","6","7","8","9","*","0","#"], id: \.self) { key in
                    Button(key) { dialNumber += key }.font(.system(size: 24, weight: .medium)).frame(maxWidth: .infinity, minHeight: 48).background(Color(uiColor: .secondarySystemBackground), in: Circle())
                }
            }.padding(.horizontal, 15)
            HStack {
                Button { notifications.insert("Simulated call attempted — no call was placed.", at: 0) } label: { Image(systemName: "phone.fill").font(.title2).padding(16).background(.green, in: Circle()).foregroundStyle(.white) }
                Button { dialNumber = String(dialNumber.dropLast()) } label: { Image(systemName: "delete.left").font(.title2).padding(16).background(Color(uiColor: .secondarySystemBackground), in: Circle()) }
            }
            Text("Demo only. No cellular call is initiated.").font(.caption).foregroundStyle(.secondary)
            Spacer()
        }.padding(12)
    }

    private var messagesPage: some View {
        VStack(spacing: 9) {
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(Array(messages.enumerated()), id: \.offset) { item in
                        HStack { Text(item.element).padding(10).background(.background, in: RoundedRectangle(cornerRadius: 14)); Spacer(minLength: 25) }
                    }
                }.padding(12)
            }
            HStack {
                TextField("Demo message", text: $messageDraft).textFieldStyle(.roundedBorder)
                Button("Send") { if !messageDraft.isEmpty { messages.append("You: \(messageDraft)"); messageDraft = "" } }.buttonStyle(.borderedProminent)
            }.padding(12)
            Text("Messages are local demo strings; no SMS or network message is sent.").font(.caption).foregroundStyle(.secondary)
        }
    }

    private var cameraPage: some View {
        VStack(spacing: 15) {
            Spacer()
            Image(systemName: "camera.viewfinder").font(.system(size: 60)).foregroundStyle(.secondary)
            Text("Camera preview").font(.headline)
            Text("Camera hardware is not accessed by this app.").font(.caption).foregroundStyle(.secondary)
            Button { demoPhotos += 1; notifications.insert("A demo photo placeholder was created.", at: 0) } label: {
                Image(systemName: "camera.circle.fill").font(.system(size: 58)).foregroundStyle(.blue)
            }
            Text("Tap to add a sample tile to Photos").font(.caption).foregroundStyle(.secondary)
            Spacer()
        }
    }

    private var photosPage: some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.flexible()), GridItem(.flexible())], spacing: 10) {
                ForEach(0..<max(4, 4 + demoPhotos), id: \.self) { index in
                    RoundedRectangle(cornerRadius: 14).fill([Color.blue, .purple, .teal, .indigo][index % 4].gradient)
                        .frame(height: 125)
                        .overlay(Image(systemName: ["mountain.2.fill", "sunset.fill", "leaf.fill", "sparkles"][index % 4]).font(.largeTitle).foregroundStyle(.white))
                }
            }.padding(12)
            Text("Sample gallery only. The app does not read your camera roll.").font(.caption).foregroundStyle(.secondary).padding()
        }
    }

    private var filesPage: some View {
        List {
            Section("Virtual files") {
                Label("readme.txt", systemImage: "doc.text")
                Label("project-plan.txt", systemImage: "doc.text")
                Label("notes.txt", systemImage: "doc.text")
            }
            Section("Storage privacy") {
                Text("These are sample filenames rendered in memory. No device files or personal documents are scanned.")
                    .font(.footnote).foregroundStyle(.secondary)
            }
        }.listStyle(.insetGrouped)
    }

    private var calendarPage: some View {
        VStack(spacing: 14) {
            DatePicker("Choose a date", selection: .constant(.now), displayedComponents: .date)
                .datePickerStyle(.graphical).padding(12)
            Text("Local calendar preview. No calendar permission is requested.").font(.caption).foregroundStyle(.secondary)
        }
    }

    private var clockPage: some View {
        VStack(spacing: 12) {
            Spacer()
            TimelineView(.periodic(from: .now, by: 1)) { context in
                Text(context.date.formatted(date: .omitted, time: .standard))
                    .font(.system(size: 39, weight: .light, design: .rounded))
            }
            Text(Date.now.formatted(date: .complete, time: .omitted)).foregroundStyle(.secondary)
            Spacer()
        }
    }

    private var weatherPage: some View {
        VStack(spacing: 12) {
            Spacer()
            Image(systemName: "sun.max.fill").font(.system(size: 55)).foregroundStyle(.yellow)
            Text("72°").font(.system(size: 48, weight: .light))
            Text("Demo conditions").font(.headline)
            Text("Forecast values are placeholders; no location is accessed.").font(.caption).foregroundStyle(.secondary)
            Spacer()
        }
    }

    private var contactsPage: some View {
        List {
            Label("Alex · Sample contact", systemImage: "person.crop.circle")
            Label("Maya · Sample contact", systemImage: "person.crop.circle")
            Section { Text("These are fictional entries. No address book access is requested.").font(.footnote).foregroundStyle(.secondary) }
        }.listStyle(.insetGrouped)
    }

    private var musicPage: some View {
        VStack(spacing: 14) {
            Spacer()
            Image(systemName: "waveform.circle.fill").font(.system(size: 90)).foregroundStyle(.pink)
            Text("OpenOS Radio").font(.title2.bold())
            Text("Demo player · no audio stream").font(.caption).foregroundStyle(.secondary)
            Button { musicPlaying.toggle() } label: {
                Label(musicPlaying ? "Pause demo" : "Play demo", systemImage: musicPlaying ? "pause.fill" : "play.fill")
            }.buttonStyle(.borderedProminent)
            Spacer()
        }
    }

    private var browserPage: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("SE Search").font(.title2.bold())
            Text("Local project start page").foregroundStyle(.secondary)
            GroupBox("About this build") { Text("External browsing is not connected. This app does not transmit your queries.").font(.footnote) }
            Spacer()
        }.padding(16)
    }

    private var storePage: some View {
        List {
            Label("Maps · planned", systemImage: "map")
            Label("Security Center · planned", systemImage: "lock.shield")
            Label("Voice Recorder · planned", systemImage: "waveform")
            Section { Text("Local catalog mockup. No apps are downloaded.").font(.footnote).foregroundStyle(.secondary) }
        }.listStyle(.insetGrouped)
    }

    private var controlCenter: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack { Text("Control Center").font(.title2.bold()); Spacer(); Button("Done") { showControlCenter = false } }
            LazyVGrid(columns: [GridItem(.flexible()), GridItem(.flexible())], spacing: 10) {
                controlTile("Wi-Fi", symbol: "wifi", isOn: $wifi)
                controlTile("Bluetooth", symbol: "bluetooth", isOn: $bluetooth)
                controlTile("Airplane", symbol: "airplane", isOn: $airplane)
                controlTile("Focus", symbol: "moon.fill", isOn: $focus)
            }
            GroupBox("Brightness · demo") { Slider(value: $brightness) }
            GroupBox("Volume · demo") { Slider(value: $volume) }
            Text("These are visual toggles only. They do not control the iPhone radios, screen brightness, or audio hardware.")
                .font(.caption).foregroundStyle(.secondary)
            Spacer()
        }
        .padding(17)
        .background(.ultraThinMaterial)
        .foregroundStyle(.white)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }

    private var notificationCenter: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack { Text("Notifications").font(.title2.bold()); Spacer(); Button("Done") { showNotifications = false } }
            if notifications.isEmpty { Text("You're all caught up.").foregroundStyle(.secondary) }
            ForEach(Array(notifications.enumerated()), id: \.offset) { item in
                Text(item.element).font(.subheadline).padding(13).frame(maxWidth: .infinity, alignment: .leading)
                    .background(.white.opacity(0.15), in: RoundedRectangle(cornerRadius: 13))
            }
            Button("Clear notifications") { notifications.removeAll() }
                .font(.caption)
                .accessibilityIdentifier("clear-notifications")
            Spacer()
        }
        .padding(17)
        .background(.ultraThinMaterial)
        .foregroundStyle(.white)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }

    private var searchPanel: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack { Text("Search apps").font(.title2.bold()); Spacer(); Button("Done") { showSearch = false; searchQuery = "" } }
            TextField("Find an app", text: $searchQuery)
                .textFieldStyle(.roundedBorder)
                .accessibilityIdentifier("search-field")
            ForEach(apps.filter { searchQuery.isEmpty || $0.name.localizedCaseInsensitiveContains(searchQuery) }) { app in
                Button { currentApp = app.id; showSearch = false; searchQuery = "" } label: {
                    Label(app.name, systemImage: app.symbol).frame(maxWidth: .infinity, alignment: .leading)
                }
                .buttonStyle(.plain)
                .padding(8)
                .accessibilityIdentifier("search-result-\(app.id)")
            }
            Spacer()
        }.padding(18).background(.ultraThinMaterial).foregroundStyle(.white)
    }

    private func controlTile(_ title: String, symbol: String, isOn: Binding<Bool>) -> some View {
        Button { isOn.wrappedValue.toggle() } label: {
            Label(title, systemImage: symbol).font(.subheadline.bold())
                .frame(maxWidth: .infinity, minHeight: 58)
                .background(isOn.wrappedValue ? Color.blue.opacity(0.8) : Color.white.opacity(0.13), in: RoundedRectangle(cornerRadius: 14))
        }.buttonStyle(.plain)
            .accessibilityIdentifier("control-toggle-\(title.replacingOccurrences(of: " ", with: "-").lowercased())")
    }

    private func detailRow(_ title: String, _ value: String) -> some View {
        HStack { Text(title).foregroundStyle(.secondary); Spacer(); Text(value).multilineTextAlignment(.trailing) }
            .font(.footnote)
    }

    private func unlock() { withAnimation(.easeInOut(duration: 0.25)) { unlocked = true } }

}

