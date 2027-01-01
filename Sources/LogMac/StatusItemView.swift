import AppKit
import Observation

/// Only include changes that can affect the pixels in the menu bar.
struct StatusItemState: Equatable {
    struct Indicator: Equatable {
        let metric: Metric
        let level: Level
        let height: CGFloat?   // nil for a dot

        init(_ metric: Metric, level: Level, percent: Double?, scale: CGFloat) {
            self.metric = metric
            self.level = level
            height = percent.map { (CGFloat(min(100, max(0, $0))) * 12 / 100 * scale).rounded() / scale }
        }
    }

    struct Alert: Equatable {
        let title: String
        let percent: String

        init(_ title: String, value: Double) {
            self.title = title
            percent = "\(Int(value.rounded()))%"
        }
    }

    let temperature: String
    let temperatureLevel: Level
    let indicators: [Indicator]
    let alert: Alert?

    var showsBars: Bool { indicators.first?.height != nil }
    var columnWidth: CGFloat { showsBars ? 7 : 5 }
    var spacing: CGFloat { showsBars ? 1.5 : 3 }
    var indicatorsWidth: CGFloat { CGFloat(indicators.count) * (columnWidth + spacing) - spacing }

    @MainActor
    init(model: StatsModel, monitor: RemoteMonitor, scale: CGFloat) {
        temperature = model.formatTemp(model.snapshot.cpuTemp)
        temperatureLevel = model.tempLevel
        let mode = model.displayMode
        let bars = mode == .bars || (mode == .auto && !model.alerting.isEmpty)
        indicators = Metric.allCases.map {
            Indicator($0, level: model.level($0), percent: bars ? model.value($0) ?? 0 : nil, scale: scale)
        }
        if mode == .dots {
            alert = nil
        } else if let metric = model.primaryAlert {
            alert = Alert(metric.label, value: model.value(metric) ?? 0)
        } else if let remote = monitor.primaryAlert {
            alert = Alert("\(remote.host.info.shortName) · \(remote.metric.label)", value: remote.value)
        } else {
            alert = nil
        }
    }
}

/// One drawing surface avoids a hierarchy of views being laid out for every status item snapshot.
@MainActor
final class StatusItemView: NSView {
    private let model: StatsModel
    private let monitor: RemoteMonitor
    private weak var item: NSStatusItem?
    private var state: StatusItemState?
    private var images: [NSAppearance.Name: NSBitmapImageRep] = [:]
    private var scale: CGFloat { window?.backingScaleFactor ?? 1 }
    private let temperatureFont = NSFont.monospacedDigitSystemFont(ofSize: 13, weight: .medium)
    private let letterFont = NSFont.systemFont(ofSize: 7, weight: .semibold)
    private let percentFont = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .semibold)

    init(item: NSStatusItem, model: StatsModel, monitor: RemoteMonitor) {
        self.item = item
        self.model = model
        self.monitor = monitor
        super.init(frame: item.button?.bounds ?? .zero)
        wantsLayer = true
        autoresizingMask = [.width, .height]
    }

    required init?(coder: NSCoder) { fatalError("Use init(item:model:monitor:)") }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    func observe() {
        let next = withObservationTracking {
            StatusItemState(model: model, monitor: monitor, scale: scale)
        } onChange: { [weak self] in
            // Observation fires before the mutation. Read the completed update on the next turn.
            DispatchQueue.main.async { self?.observe() }
        }
        apply(next)
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        needsDisplay = true
        apply(StatusItemState(model: model, monitor: monitor, scale: scale))
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    private func apply(_ next: StatusItemState) {
        guard state != next else { return }
        state = next
        let width = ceil(contentWidth(next)) + 12
        if item?.length != width { item?.length = width }
        images.removeAll(keepingCapacity: true)
        needsDisplay = true
    }

    private func size(_ text: String, _ font: NSFont) -> NSSize {
        (text as NSString).size(withAttributes: [.font: font])
    }

    private func contentWidth(_ state: StatusItemState) -> CGFloat {
        var width = size(state.temperature, temperatureFont).width + 6 + state.indicatorsWidth
        if let alert = state.alert {
            width += 6 + max(size(alert.title, letterFont).width, size(alert.percent, percentFont).width)
        }
        return width
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let state else { return }
        // AppKit can ask for several menu bar snapshots for a single update.
        let appearance = NSAppearance.currentDrawing().name
        if let image = images[appearance], image.size == bounds.size,
           image.pixelsWide == Int((bounds.width * scale).rounded()) {
            image.draw(in: bounds)
        } else {
            guard let cache = bitmapImageRepForCachingDisplay(in: bounds),
                  let context = NSGraphicsContext(bitmapImageRep: cache) else {
                render(state, in: bounds)
                return
            }
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = context
            render(state, in: bounds)
            NSGraphicsContext.restoreGraphicsState()
            images[appearance] = cache
            cache.draw(in: bounds)
        }
    }

    private func render(_ state: StatusItemState, in bounds: NSRect) {
        let mid = bounds.midY
        let scale = scale
        func align(_ value: CGFloat) -> CGFloat { (value * scale).rounded() / scale }
        func text(_ value: String, _ font: NSFont, _ color: NSColor, left: CGFloat, centerY: CGFloat) {
            let point = NSPoint(x: align(left), y: align(centerY - size(value, font).height / 2))
            (value as NSString).draw(at: point, withAttributes: [.font: font, .foregroundColor: color])
        }
        var x = (bounds.width - contentWidth(state)) / 2
        let color: NSColor = state.temperatureLevel == .normal ? .labelColor : NSColor(state.temperatureLevel.barColor)
        text(state.temperature, temperatureFont, color, left: x, centerY: mid)
        x += size(state.temperature, temperatureFont).width + 6
        let indicatorsStart = x
        for indicator in state.indicators {
            if let height = indicator.height {
                let rect = NSRect(x: align(x + 1.5), y: align(mid - 1.5), width: 4, height: 12)
                let path = NSBezierPath(roundedRect: rect, xRadius: 1.5, yRadius: 1.5)
                NSColor.labelColor.withAlphaComponent(0.18).setFill()
                path.fill()
                NSGraphicsContext.saveGraphicsState()
                path.addClip()
                NSColor(indicator.level.barColor).setFill()
                NSRect(x: rect.minX, y: rect.minY, width: rect.width, height: height).fill()
                NSGraphicsContext.restoreGraphicsState()
                let letter = indicator.metric.letter
                text(letter, letterFont, .secondaryLabelColor, left: rect.midX - size(letter, letterFont).width / 2, centerY: mid - 6.5)
            } else {
                NSColor(indicator.level.dotColor).setFill()
                NSBezierPath(ovalIn: NSRect(x: align(x), y: align(mid - 2.5), width: 5, height: 5)).fill()
            }
            x += state.columnWidth + state.spacing
        }
        if let alert = state.alert {
            x = indicatorsStart + state.indicatorsWidth + 6
            text(alert.title, letterFont, .systemRed, left: x, centerY: mid + 6)
            text(alert.percent, percentFont, .systemRed, left: x, centerY: mid - 4)
        }
    }
}
