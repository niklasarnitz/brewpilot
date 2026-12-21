import CryptoKit
import ExpoModulesCore
import Foundation
import Security

private struct LanFailure: LocalizedError {
  let errorDescription: String?
  init(_ message: String) { errorDescription = message }
}

private final class PinnedServer: NSObject, URLSessionTaskDelegate, Sendable {
  let pin: Data

  init(_ pin: Data) { self.pin = pin }

  func urlSession(_ session: URLSession, didReceive challenge: URLAuthenticationChallenge,
                  completionHandler: @escaping (URLSession.AuthChallengeDisposition, URLCredential?) -> Void) {
    // The BLE-enrolled DER digest is the trust anchor; no TOFU, default trust or hostname bypass on its own.
    guard challenge.protectionSpace.authenticationMethod == NSURLAuthenticationMethodServerTrust,
          let trust = challenge.protectionSpace.serverTrust,
          let certificate = (SecTrustCopyCertificateChain(trust) as? [SecCertificate])?.first,
          Data(SHA256.hash(data: SecCertificateCopyData(certificate) as Data)) == pin else {
      completionHandler(.cancelAuthenticationChallenge, nil)
      return
    }
    completionHandler(.useCredential, URLCredential(trust: trust))
  }

  func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                  newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
    completionHandler(nil)
  }

  func urlSession(_ session: URLSession, task: URLSessionTask,
                  needNewBodyStream completionHandler: @escaping @Sendable (InputStream?) -> Void) {
    completionHandler(nil)
  }
}

private final class BonjourScan: NSObject, NetServiceBrowserDelegate, NetServiceDelegate {
  private let browser = NetServiceBrowser()
  private var services: [String: NetService] = [:]
  private var results: [String: [String: String]] = [:]

  @MainActor static func run() async -> [[String: String]] {
    let scan = BonjourScan()
    scan.browser.delegate = scan
    scan.browser.searchForServices(ofType: "_brewpilot._tcp.", inDomain: "local.")
    try? await Task.sleep(nanoseconds: 3_000_000_000)
    scan.browser.stop()
    for service in scan.services.values { service.stop() }
    return Array(scan.results.values)
  }

  func netServiceBrowser(_ browser: NetServiceBrowser, didFind service: NetService, moreComing: Bool) {
    services[service.name] = service
    service.delegate = self
    service.resolve(withTimeout: 2)
  }

  func netServiceBrowser(_ browser: NetServiceBrowser, didRemove service: NetService, moreComing: Bool) {
    services.removeValue(forKey: service.name)?.stop()
    results.removeValue(forKey: service.name)
  }

  func netServiceDidResolveAddress(_ service: NetService) {
    guard services[service.name] === service, service.port == 443, let host = service.hostName,
          let txt = service.txtRecordData(), let identity = NetService.dictionary(fromTXTRecord: txt)["id"],
          let id = String(data: identity, encoding: .utf8) else { return }
    results[service.name] = ["identity": id, "address": host]
  }
}

public class BrewPilotLanModule: Module {
  public func definition() -> ModuleDefinition {
    Name("BrewPilotLan")

    AsyncFunction("discover") { () async -> [[String: String]] in
      await BonjourScan.run()
    }

    AsyncFunction("exchange") { (host: String, route: String, pin: String, bearer: String, payload: String) async throws -> [String: Any] in
      let install = route == "firmwareInstall"
      let check = route == "firmware/check"
      let read = route == "status" || route == "firmware"
      guard let digest = Data(base64Encoded: pin), digest.count == 32,
            bearer.utf8.count == 64, bearer.utf8.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }),
            let body = Data(base64Encoded: payload), body.count <= 172,
            read || install || check || route == "session" || route == "command",
            !(read || check) || body.isEmpty,
            !install || (body.count == 32 && body.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }))
      else { throw LanFailure("Invalid LAN request") }
      var components = URLComponents()
      components.scheme = "https"
      components.host = host
      components.port = 443
      components.path = install ? "/v3/firmware" : "/v3/\(route)"
      guard let url = components.url, url.host() == host else { throw LanFailure("Invalid LAN address") }
      var request = URLRequest(url: url)
      request.httpMethod = read ? "GET" : "POST"
      if install {
        // A data task uses this stream once. The delegate refuses replacement streams.
        request.httpBodyStream = InputStream(data: body)
        request.setValue("32", forHTTPHeaderField: "Content-Length")
      } else if !read {
        request.httpBody = body
      }
      request.setValue(install ? "text/plain" : "application/octet-stream", forHTTPHeaderField: "Content-Type")
      request.setValue("Bearer \(bearer)", forHTTPHeaderField: "Authorization")
      if route == "status" { request.setValue("2", forHTTPHeaderField: "X-BrewPilot-Status-Version") }

      let config = URLSessionConfiguration.ephemeral
      config.timeoutIntervalForRequest = 4
      config.timeoutIntervalForResource = 5
      config.httpShouldSetCookies = false
      config.urlCredentialStorage = nil
      config.urlCache = nil
      let session = URLSession(configuration: config, delegate: PinnedServer(digest), delegateQueue: nil)
      defer { session.invalidateAndCancel() }
      let (bytes, response) = try await session.bytes(for: request)
      guard let http = response as? HTTPURLResponse else { throw LanFailure("Invalid LAN response") }
      let status = http.statusCode
      let expectedStatus = install || check ? 202 : 200
      guard status == expectedStatus else { return ["status": status, "body": ""] }
      let limit = switch route {
      case "firmwareInstall", "firmware/check": 0
      case "firmware": 4096
      default: 244
      }
      var reply = Data()
      for try await byte in bytes {
        guard reply.count < limit else { throw LanFailure("LAN reply too large") }
        reply.append(byte)
      }
      return ["status": status, "body": reply.base64EncodedString()]
    }
  }
}
