// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 RealtekRTL8822C contributors.

import AppKit

@MainActor
enum MenuWindowStyle {
    static func installMaterial(in window: NSWindow) -> NSVisualEffectView {
        let material = NSVisualEffectView()
        material.material = .popover
        material.blendingMode = .behindWindow
        material.state = .followsWindowActiveState
        window.titlebarAppearsTransparent = true
        window.isOpaque = false
        window.backgroundColor = .clear
        window.contentView = material
        return material
    }

    static func symbol(_ name: String, label: String) -> NSImage? {
        NSImage(systemSymbolName: name, accessibilityDescription: label)?
            .withSymbolConfiguration(.init(pointSize: 13, weight: .medium))
    }
}

@MainActor
final class MenuDialog: NSObject, NSWindowDelegate {
    enum Result {
        case accept, alternate, cancel
    }

    private let panel: NSPanel
    private var result = Result.cancel

    init(title: String, detail: String, fields: [NSView] = [],
         accept: String, alternate: String? = nil, dismiss: String? = "Cancel") {
        let width: CGFloat = 440
        let padding: CGFloat = 22
        let contentWidth = width - padding * 2
        panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: width, height: 200),
                        styleMask: [.titled, .closable, .fullSizeContentView],
                        backing: .buffered, defer: false)
        super.init()
        panel.delegate = self
        panel.title = title
        panel.titleVisibility = .hidden
        panel.isReleasedWhenClosed = false
        let material = MenuWindowStyle.installMaterial(in: panel)

        let heading = NSTextField(wrappingLabelWithString: title)
        heading.font = .systemFont(ofSize: 18, weight: .semibold)
        heading.maximumNumberOfLines = 2
        heading.preferredMaxLayoutWidth = contentWidth
        let explanation = NSTextField(wrappingLabelWithString: detail)
        explanation.font = .systemFont(ofSize: 13)
        explanation.textColor = .secondaryLabelColor
        explanation.preferredMaxLayoutWidth = contentWidth

        let actions = NSStackView()
        actions.orientation = .horizontal
        actions.spacing = 8
        if let alternate {
            actions.addArrangedSubview(NSButton(title: alternate, target: self,
                                                action: #selector(chooseAlternate)))
        }
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        actions.addArrangedSubview(spacer)
        if let dismiss {
            let cancel = NSButton(title: dismiss, target: self, action: #selector(chooseCancel))
            cancel.keyEquivalent = "\u{1b}"
            actions.addArrangedSubview(cancel)
        }
        let primary = NSButton(title: accept, target: self, action: #selector(chooseAccept))
        primary.keyEquivalent = "\r"
        actions.addArrangedSubview(primary)

        let stack = NSStackView(views: [heading, explanation] + fields + [actions])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        if let last = fields.last {
            stack.setCustomSpacing(18, after: last)
        } else {
            stack.setCustomSpacing(18, after: explanation)
        }
        stack.translatesAutoresizingMaskIntoConstraints = false
        for view in stack.arrangedSubviews {
            view.widthAnchor.constraint(equalToConstant: contentWidth).isActive = true
        }
        let titleBarHeight = panel.frame.height - panel.contentLayoutRect.height
        panel.setContentSize(NSSize(width: width,
                                    height: ceil(stack.fittingSize.height) + padding * 2 + titleBarHeight))
        material.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: material.leadingAnchor, constant: padding),
            stack.topAnchor.constraint(equalTo: material.topAnchor, constant: titleBarHeight + padding)
        ])
    }

    func run(firstResponder: NSView? = nil) -> Result {
        result = .cancel
        panel.initialFirstResponder = firstResponder
        panel.center()
        NSApp.activate(ignoringOtherApps: true)
        NSApp.runModal(for: panel)
        panel.orderOut(nil)
        panel.makeFirstResponder(nil)
        return result
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        chooseCancel()
        return false
    }

    @objc private func chooseAccept() {
        result = .accept
        NSApp.stopModal()
    }

    @objc private func chooseAlternate() {
        result = .alternate
        NSApp.stopModal()
    }

    @objc private func chooseCancel() {
        result = .cancel
        NSApp.stopModal()
    }
}
