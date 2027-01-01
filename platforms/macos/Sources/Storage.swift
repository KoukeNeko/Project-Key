import CryptoKit
import Foundation
import Security

private let lock = NSLock()
private var cachedKey: SymmetricKey?
private var unavailable = false

@_cdecl("PKStorageUnavailable")
public func storageUnavailable() -> Bool {
  guard lock.try() else { return false }
  defer { lock.unlock() }
  return unavailable
}

// Use the login keychain shared by the input method and its settings app.
// Keychain access denial must never be interpreted as a missing key.
@_cdecl("PKPrepareStorage")
public func prepareStorage(_ interactive: Bool, _ create: Bool) -> Bool {
  storageKey(create: create, interactive: interactive) != nil
}

// The settings app may have unlocked the keychain: let the next request look again.
@_cdecl("PKRetryStorage")
public func retryStorage() {
  guard lock.try() else { return }
  unavailable = false
  lock.unlock()
}

private func storageKey(create: Bool, interactive: Bool) -> SymmetricKey? {
  // An explicit authorization can wait for a password. Never queue typing behind it.
  guard lock.try() else { return nil }
  defer { lock.unlock() }
  if let cachedKey { return cachedKey }
  guard interactive || !unavailable else { return nil }
  defer { unavailable = cachedKey == nil }

  // The file-based login keychain needs the legacy interaction switch for
  // both lookup and creation. Restore it before releasing the lock.
  var previous = DarwinBoolean(false)
  if !interactive {
    guard SecKeychainGetUserInteractionAllowed(&previous) == errSecSuccess,
          SecKeychainSetUserInteractionAllowed(false) == errSecSuccess else { return nil }
  }
  defer {
    if !interactive { _ = SecKeychainSetUserInteractionAllowed(previous.boolValue) }
  }
  let item: [String: Any] = [
    kSecClass as String: kSecClassGenericPassword,
    kSecAttrService as String: "Project Key Local Storage",
    kSecAttrAccount as String: "AES-GCM-v1",
    kSecAttrSynchronizable as String: false
  ]
  var query = item
  query[kSecReturnData as String] = true
  for _ in 0..<2 {
    var result: CFTypeRef?
    let status = SecItemCopyMatching(query as CFDictionary, &result)
    if status == errSecSuccess, let data = result as? Data, data.count == 32 {
      cachedKey = SymmetricKey(data: data)
      return cachedKey
    }
    guard status == errSecItemNotFound, create else { return nil }
    let key = SymmetricKey(size: .bits256)
    var add = item
    add[kSecValueData as String] = key.withUnsafeBytes { Data($0) }
    let saved = SecItemAdd(add as CFDictionary, nil)
    if saved == errSecDuplicateItem { continue }
    guard saved == errSecSuccess else { return nil }
    cachedKey = key
    return key
  }
  return nil
}

// Caller reserves input length plus 12 bytes of nonce and 16 bytes of tag.
@_cdecl("PKTransformStorage")
public func transformStorage(_ encrypt: Int32, _ bytes: UnsafePointer<UInt8>, _ count: Int,
                             _ output: UnsafeMutablePointer<UInt8>) -> Int {
  // File operations never call Security or wait for a pending prompt.
  guard lock.try() else { return -1 }
  let key = cachedKey
  lock.unlock()
  guard let key else { return -1 }
  do {
    let input = Data(bytes: bytes, count: count)
    let result: Data
    if encrypt != 0 {
      guard let combined = try AES.GCM.seal(input, using: key).combined else { return -1 }
      result = combined
    } else {
      result = try AES.GCM.open(AES.GCM.SealedBox(combined: input), using: key)
    }
    result.copyBytes(to: output, count: result.count)
    return result.count
  } catch { return -1 }
}
