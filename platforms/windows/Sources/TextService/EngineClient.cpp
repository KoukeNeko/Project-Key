#include "TextService/EngineClient.h"

#include "Common/Process.h"
#include "Common/Win.h"
#include "TextService/Globals.h"

namespace ProjectKey {

namespace {

constexpr DWORD kBusyPipeWaitMs = 500;
// A server on a busy computer can take far longer than usual and still answer, so a reply is waited for
// this long; after one that never came, only briefly, so a hung server does not stop every key this long.
constexpr DWORD kReplyTimeoutMs = 2000;
constexpr DWORD kStalledReplyTimeoutMs = 500;
constexpr DWORD kLaunchWaitMs = 3000;
// After a server that did not come up, keys are not held up again by another try for this long.
constexpr DWORD kRelaunchAfterFailureMs = 60000;
constexpr size_t kMaxReply = 1 << 20;  // far beyond any real reply; a bigger one is not the server's

// Whether this process runs as the user signs in: medium integrity, not elevated.
bool PlainUser() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  TOKEN_ELEVATION elevation{};
  DWORD size = sizeof(elevation);
  bool plain = GetTokenInformation(token, TokenElevation, &elevation, size, &size) && !elevation.TokenIsElevated;
  BYTE label[64];
  if (plain && GetTokenInformation(token, TokenIntegrityLevel, label, sizeof(label), &size)) {
    PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    DWORD rid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    plain = rid == SECURITY_MANDATORY_MEDIUM_RID;
  } else {
    plain = false;
  }
  CloseHandle(token);
  return plain;
}

// Starts the server next to this DLL. Only from a process with the user's plain
// token: from an app container it would inherit the sandbox, from an elevated or
// low-integrity app that app's rights. Full-trust MSIX apps pass this check and
// break away from their package via LaunchUnpackaged. The installer also starts
// it at sign-in. Returns the started process for the caller to close, or nullptr.
HANDLE LaunchServer() {
  if (InAppContainer() || !PlainUser()) return nullptr;
  std::wstring path = ModuleDirectory(gInstance) + kServerExe;
  return LaunchUnpackaged(path.c_str(), L"\"" + path + L"\"", CREATE_NO_WINDOW | DETACHED_PROCESS);
}

}  // namespace

bool EngineClient::openSecureSession() {
  if (secureSession_) return true;
  // The DLL stays loaded: its windows' thread runs in it.
  HMODULE engine = LoadLibraryExW(secureDll_.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!engine) return false;
  auto open = reinterpret_cast<SecureOpen>(GetProcAddress(engine, kSecureOpenExport));
  secureSend_ = reinterpret_cast<SecureSend>(GetProcAddress(engine, kSecureSendExport));
  secureClose_ = reinterpret_cast<SecureClose>(GetProcAddress(engine, kSecureCloseExport));
  if (!open || !secureSend_ || !secureClose_) return false;
  secureSession_ = open();
  if (!secureSession_) return false;
  newSession_ = true;
  return true;
}

std::optional<std::string> EngineClient::transactSecure(const std::string& request) {
  std::string reply;
  auto keep = [](void* context, const char* bytes, size_t size) { static_cast<std::string*>(context)->assign(bytes, size); };
  if (!secureSend_(secureSession_, request.data(), request.size(), keep, &reply)) return std::nullopt;
  return reply;
}

bool EngineClient::connect() {
  if (!secureDll_.empty()) return openSecureSession();
  if (pipe_ != INVALID_HANDLE_VALUE) return true;
  const std::wstring& name = pipeName_;
  for (int attempt = 0; attempt < 2; attempt++) {
    // The server may identify this client but not act as it. Request client R/W rights without
    // FILE_CREATE_PIPE_INSTANCE so AppContainers matching the 0x12019b ACE succeed.
    constexpr DWORD kPipeClientAccess = (FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~FILE_CREATE_PIPE_INSTANCE;
    pipe_ = CreateFileW(name.c_str(), kPipeClientAccess, 0, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe_ != INVALID_HANDLE_VALUE) break;
    DWORD error = GetLastError();
    if (error == ERROR_PIPE_BUSY) {
      if (!WaitNamedPipeW(name.c_str(), kBusyPipeWaitMs)) return false;
      continue;
    }
    // No server: start one, at most every few seconds (every minute after one that failed), and
    // wait for its pipe, or for it to exit first.
    if (error != ERROR_FILE_NOT_FOUND || attempt > 0) return false;
    DWORD now = GetTickCount();
    if (lastLaunch_ && now - lastLaunch_ < (launchFailed_ ? kRelaunchAfterFailureMs : kLaunchWaitMs)) return false;
    lastLaunch_ = now;
    HANDLE process = LaunchServer();
    launchFailed_ = true;
    if (!process) return false;
    for (DWORD waited = 0; waited < kLaunchWaitMs; waited += 50) {
      if (WaitNamedPipeW(name.c_str(), 1)) {
        launchFailed_ = false;
        break;
      }
      if (WaitForSingleObject(process, 50) == WAIT_OBJECT_0) break;  // it exited without serving
    }
    CloseHandle(process);
  }
  if (pipe_ == INVALID_HANDLE_VALUE) return false;
  // Keys go only to the installed server: any process of this user could serve a pipe of
  // that name. A sandbox that cannot read another process's image (an app container)
  // has only the pipe's own access rules.
  ULONG server = 0;
  std::wstring image = GetNamedPipeServerProcessId(pipe_, &server) ? ProcessImage(server) : L"?";
  // Fail closed for normal processes: only an AppContainer sandbox is permitted an unreadable server image.
  if ((image.empty() && !InAppContainer()) || (!image.empty() && !SamePath(image, ModuleDirectory(gInstance) + kServerExe))) {
    disconnect();
    return false;
  }
  newSession_ = true;
  launchFailed_ = false;
  DWORD mode = PIPE_READMODE_MESSAGE;
  SetNamedPipeHandleState(pipe_, &mode, nullptr, nullptr);
  if (!event_) event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!event_) {
    disconnect();
    return false;
  }
  return true;
}

void EngineClient::disconnect() {
  if (secureSession_) secureClose_(std::exchange(secureSession_, nullptr));
  if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
  pipe_ = INVALID_HANDLE_VALUE;
}

std::optional<std::string> EngineClient::transact(const std::string& request, DWORD timeoutMs) {
  timedOut_ = false;
  if (!secureDll_.empty()) return transactSecure(request);
  enum Result { kDone, kMore, kFailed };
  const ULONGLONG deadline = GetTickCount64() + timeoutMs;
  // Waits for an overlapped operation within the total remaining deadline.
  auto finish = [&](BOOL ok, OVERLAPPED& overlapped, DWORD& transferred) {
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
      ULONGLONG now = GetTickCount64();
      DWORD remaining = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
      if (WaitForSingleObject(event_, remaining) != WAIT_OBJECT_0) {
        timedOut_ = true;
        CancelIoEx(pipe_, &overlapped);
        GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE);
        return kFailed;
      }
      ok = GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE);
    }
    if (ok) return kDone;
    return GetLastError() == ERROR_MORE_DATA ? kMore : kFailed;
  };
  constexpr DWORD kChunk = 16384;
  std::string reply(kChunk, '\0');
  OVERLAPPED overlapped{};
  overlapped.hEvent = event_;
  ResetEvent(event_);
  DWORD read = 0;
  Result result = finish(TransactNamedPipe(pipe_, const_cast<char*>(request.data()), static_cast<DWORD>(request.size()),
                                           reply.data(), kChunk, &read, &overlapped),
                         overlapped, read);
  size_t total = read;
  // A reply longer than the buffer: read the rest of the message.
  while (result == kMore) {
    if (total + kChunk > kMaxReply) {
      CancelIoEx(pipe_, nullptr);
      return std::nullopt;
    }
    reply.resize(total + kChunk);
    overlapped = {};
    overlapped.hEvent = event_;
    ResetEvent(event_);
    read = 0;
    result = finish(ReadFile(pipe_, reply.data() + total, kChunk, &read, &overlapped), overlapped, read);
    total += read;
  }
  if (result == kFailed) return std::nullopt;
  reply.resize(total);
  return reply;
}

std::optional<Protocol::Reply> EngineClient::send(const Protocol::Message& message) {
  std::string request = Protocol::WriteMessage(message);
  // Opening the audio capture device on kDictationKey takes a while even on a server that answers.
  DWORD timeoutMs = stalled_ && message.type != Protocol::Request::kDictationKey ? kStalledReplyTimeoutMs : kReplyTimeoutMs;
  // A server restarted since the last request drops the old connection: reconnect once.
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!connect()) return std::nullopt;
    std::optional<std::string> bytes = transact(request, timeoutMs);
    if (bytes) {
      Protocol::Reply reply;
      if (Protocol::ReadReply(*bytes, reply)) {
        stalled_ = false;
        return reply;
      }
    }
    disconnect();
    // A slow server still has the request and will act on it: sending it again would type the key twice.
    if (timedOut_) {
      stalled_ = true;
      break;
    }
  }
  return std::nullopt;
}

}  // namespace ProjectKey
