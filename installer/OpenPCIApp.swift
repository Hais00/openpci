// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import SwiftUI
import Combine
import SystemExtensions

final class ExtensionController: NSObject, ObservableObject, OSSystemExtensionRequestDelegate {
    enum Operation {
        case install, uninstall

        var pendingMessage: String {
            switch self {
            case .install: return "Installing OpenPCI…"
            case .uninstall: return "Uninstalling OpenPCI…"
            }
        }

        var completionMessage: String {
            switch self {
            case .install: return "OpenPCI is installed."
            case .uninstall: return "OpenPCI is uninstalled."
            }
        }
    }

    static let extensionID = "org.openpci.driver"
    @Published private(set) var status = "Install or uninstall the OpenPCI driver."
    @Published private var operation: Operation?

    var requestPending: Bool { operation != nil }

    func submit(_ operation: Operation) {
        guard !requestPending else { return }
        self.operation = operation
        status = operation.pendingMessage
        let request = operation == .install
            ? OSSystemExtensionRequest.activationRequest(forExtensionWithIdentifier: Self.extensionID, queue: .main)
            : OSSystemExtensionRequest.deactivationRequest(forExtensionWithIdentifier: Self.extensionID, queue: .main)
        request.delegate = self
        OSSystemExtensionManager.shared.submitRequest(request)
    }

    func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        status = "Approve OpenPCI in System Settings to continue."
    }

    func request(_ request: OSSystemExtensionRequest, didFinishWithResult result: OSSystemExtensionRequest.Result) {
        if result == .completed {
            status = operation?.completionMessage ?? "The OpenPCI request completed."
        } else {
            status = "Restart your Mac to complete the OpenPCI request."
        }
        operation = nil
    }

    func request(_ request: OSSystemExtensionRequest, didFailWithError error: Error) {
        let detail = error as NSError
        status = "The OpenPCI request failed. macOS error \(detail.code)."
        operation = nil
    }

    func request(_ request: OSSystemExtensionRequest,
                 actionForReplacingExtension existing: OSSystemExtensionProperties,
                 withExtension replacement: OSSystemExtensionProperties) -> OSSystemExtensionRequest.ReplacementAction {
        status = "Updating OpenPCI to build \(replacement.bundleVersion)…"
        return .replace
    }
}

struct OpenPCIApp: App {
    @StateObject private var controller = ExtensionController()

    var body: some Scene {
        Window("OpenPCI", id: "control-panel") {
            VStack(alignment: .leading, spacing: 16) {
                Text(controller.status)
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                HStack {
                    Button("Install") { controller.submit(.install) }
                    Button("Uninstall", role: .destructive) { controller.submit(.uninstall) }
                }
                .disabled(controller.requestPending)
            }
            .padding(24)
            .frame(width: 360)
        }
        .windowResizability(.contentSize)
    }
}
