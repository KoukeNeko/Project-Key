// ProjectKeySecure.dll: the engine inside the app, for the secure desktop (UAC and the sign-in
// screen). The app there runs as SYSTEM and cannot reach the user's server, so the text service
// loads this instead and exchanges the same Protocol bytes with it. It learns nothing, records
// nothing, starts no program and opens no connection.
#pragma once

#include <cstddef>

namespace ProjectKey {

constexpr const wchar_t* kSecureEngineDll = L"ProjectKeySecure.dll";

// Receives a serialized reply.
using SecureReplySink = void (*)(void* context, const char* bytes, size_t size);

// The exports, by name: a session as one pipe connection has, or nullptr when the models cannot be
// loaded; one request answered through `sink`, false when it cannot be read; the session's end.
using SecureOpen = void* (*)();
using SecureSend = bool (*)(void* session, const char* request, size_t size, SecureReplySink sink, void* context);
using SecureClose = void (*)(void* session);

constexpr const char* kSecureOpenExport = "ProjectKeyOpenSession";
constexpr const char* kSecureSendExport = "ProjectKeySend";
constexpr const char* kSecureCloseExport = "ProjectKeyCloseSession";

}  // namespace ProjectKey
