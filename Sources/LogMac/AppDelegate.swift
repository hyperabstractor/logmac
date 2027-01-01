import AppKit
import SwiftUI

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate, NSPopoverDelegate {
    private let model = StatsModel()
    private let store = PairingStore()
    private lazy var monitor = RemoteMonitor(store: store)
    private lazy var server = SharingServer(store: store) { [model] in model.snapshot }
    private var statusItem: NSStatusItem!
    private let popover = NSPopover()

    func applicationDidFinishLaunching(_ notification: Notification) {
        statusItem = NSStatusBar.system.statusItem(withLength: 60)
        guard let button = statusItem.button else { return }

        monitor.threshold = { [model] in model.threshold(for: $0) }

        let content = StatusItemView(item: statusItem, model: model, monitor: monitor)
        button.addSubview(content)
        content.observe()
        button.setAccessibilityLabel("System stats")
        button.target = self
        button.action = #selector(togglePopover(_:))
        button.sendAction(on: [.leftMouseUp, .rightMouseUp])

        popover.behavior = .transient
        popover.delegate = self

        // A Mac asking to pair needs the code on screen to be compared.
        server.onPairingRequest = { [weak self] in self?.showPopover() }

        model.start()
        server.activate()
        monitor.start()
    }

    @objc private func togglePopover(_ sender: Any?) {
        if popover.isShown {
            popover.performClose(sender)
        } else {
            showPopover()
        }
    }

    private func showPopover() {
        guard let button = statusItem.button, !popover.isShown else { return }
        let controller = NSHostingController(rootView: PopoverView(model: model, monitor: monitor, server: server))
        controller.sizingOptions = .preferredContentSize
        popover.contentViewController = controller
        NSApp.activate()
        popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
        popover.contentViewController?.view.window?.makeKey()
        button.highlight(true)
    }

    func popoverDidClose(_ notification: Notification) {
        // A hidden SwiftUI tree still observes stats and animates every bar.
        popover.contentViewController = nil
        statusItem.button?.highlight(false)
    }
}
