import AudioLink
import EasyKit
import EasyUpdater
import ServiceManagement
import SwiftUI

struct SettingsView: View {
    @ObservedObject var studio: Studio; let updater: AppUpdater?, add: () -> Void
    @State private var login = SMAppService.mainApp.status == .enabled; @State private var error: String?; @State private var forgetting: Peer?
    var body: some View {
        Form {
            Section("Computers") {
                ForEach(studio.settings.peers) { p in
                    let now = studio.peer(p.id)
                    HStack(spacing: 10) {
                        Image(systemName: symbol(kind: now.state.kind, os: now.state.os)).frame(width: 24).foregroundStyle(T.inkSecondary)
                        VStack(alignment: .leading, spacing: 1) { Text(now.name); Text(now.online ? now.address : tr("Not reachable")).font(T.label).foregroundStyle(T.inkSecondary) }
                        Spacer(); if now.online, now.roundTrip > 0 { Text(String(format: tr("%.1f ms there and back"), now.roundTrip)).font(T.label).monospacedDigit().foregroundStyle(T.inkSecondary) }
                        Button("Forget…") { forgetting = p }
                    }
                }
                Button("Add a computer…", systemImage: "plus", action: add)
                Toggle(isOn: $studio.settings.visible) { Text("Let new computers find this one"); Text("Turn this off once all your computers are connected. They keep working.") }
            }
            Section("Delay") { Picker("Delay", selection: $studio.settings.mode) { ForEach(Mode.allCases, id: \.self) { m in VStack(alignment: .leading) { Text(ModePicker.name(m)); Text(ModePicker.hint(m)).font(T.label).foregroundStyle(T.inkSecondary) }.tag(m) } }.pickerStyle(.radioGroup).labelsHidden() }
            Section("Virtual microphone") {
                HStack {
                    VStack(alignment: .leading, spacing: 2) { Text("Easy Network Mic"); Text("Lets call and recording apps on this Mac use sound from another computer as their microphone.").font(T.label).foregroundStyle(T.inkSecondary).fixedSize(horizontal: false, vertical: true) }
                    Spacer()
                    switch studio.catalog.driver {
                    case .current: StatusChip(tr("Installed"), state: .live)
                    case .outdated: Button("Update…", action: installDriver)
                    case .missing: Button("Install…", action: installDriver)
                    }
                }
                if studio.catalog.driver != .current { Text("Asks for your password and briefly interrupts all sound on this Mac. Not during a call.").font(T.label).foregroundStyle(T.inkSecondary) }
            }
            Section("General") {
                Toggle("Open at login", isOn: Binding(get: { login }, set: setLogin))
                Toggle("Continue where it stopped when the app opens", isOn: $studio.settings.resume)
                if let updater { UpdateSettings(updater) }
                if let error { Problem(text: error) }
            }
        }.formStyle(.grouped).frame(width: 520, height: 620)
            .confirmationDialog(tr("Forget %@?", forgetting?.name ?? ""), isPresented: Binding(get: { forgetting != nil }, set: { if !$0 { forgetting = nil } })) { Button("Forget", role: .destructive) { if let p = forgetting { studio.settings.forget(p.id) }; forgetting = nil } } message: { Text("The sound between both computers stops. To use it again, connect them anew.") }
    }
    private func installDriver() { if let url = Bundle.main.url(forResource: "EasyNetworkMic", withExtension: "pkg") { NSWorkspace.shared.open(url) } }
    private func setLogin(_ on: Bool) {
        do { if on { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }; error = nil } catch { self.error = error.localizedDescription }
        login = SMAppService.mainApp.status == .enabled; if SMAppService.mainApp.status == .requiresApproval { SMAppService.openSystemSettingsLoginItems() }
    }
}
