#pragma once
/// @file
/// widgetbox::code: the byte stream an LSP client talks over. The stdio adapter over a ChildProcess
/// is one implementation; a named-pipe transport can be another, with no change to the client.
/// Part of the LSP client: like lsp_client.hpp it needs WB_CODE_HAS_LSP (stdioTransport is built
/// only with the client).

#if !defined(WB_CODE_HAS_LSP) || !WB_CODE_HAS_LSP
#error "widgetbox/code/lsp_transport.hpp needs the LSP client: configure with -DWIDGETBOX_CODE_LSP=ON (desktop only)"
#endif

#include <memory>
#include <optional>
#include <span>
#include <string>

#include "widgetbox/process.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// A duplex byte stream to one language server plus its lifetime. After the client is constructed
/// with it, every call (the destructor included) is made on the client's I/O thread only, one call
/// at a time. Every call is non-blocking, except terminate(), which may wait for the reap.
///
/// Lifetime: when terminate() or the destructor blocks (a child that cannot be reaped), the client
/// stops waiting after a bound and detaches its I/O thread, which finishes the teardown later. So
/// a transport may outlive the client, its Context, the ProcessLauncher that made it and the App
/// (and with it the platform library, already shut down): it must own or co-own everything it
/// still uses in terminate() and its destructor, or touch nothing that those may have released.
///
/// The IoResult contract of process.hpp holds: a result may carry bytes > 0 together with Closed
/// or Error, and the caller consumes the bytes first; on read and write, Error counts as closed.
class LspTransport {
public:
    virtual ~LspTransport() = default;
    /// The server's messages (its standard output).
    virtual IoResult read(std::span<std::byte> out) = 0;
    /// The server's diagnostic text (its standard error). Closed when there is none.
    virtual IoResult readError(std::span<std::byte> /*out*/) { return {0, IoStatus::Closed}; }
    /// Our messages to the server (its standard input). May take fewer bytes than offered, or
    /// none (NotReady) when the server is not reading.
    virtual IoResult write(std::span<const std::byte> in) = 0;
    /// Signals end of input to the server. Idempotent.
    virtual void closeInput() = 0;
    /// Force-stops the server and reaps it. Idempotent; exitCode() reports a value afterwards.
    virtual void terminate() = 0;
    /// The server's exit code once it has exited, else nullopt.
    virtual std::optional<int> exitCode() = 0;
    /// Called once on the I/O thread as it finishes, after terminate() and right before the
    /// transport is destroyed there: frees what the backend keeps for that thread (see
    /// ChildProcess::releaseThreadResources). The default does nothing; a transport that wraps a
    /// ChildProcess or another transport must forward it.
    virtual void releaseThreadResources() {}
};

/// The stdio transport: a thin adapter over the ChildProcess `launcher` starts for `spec` (the
/// server's standard output, error and input). Null on failure, with the launcher's message in
/// `*error` when given. terminate() kills the child (force) and waits for its exit code. It owns
/// only the ChildProcess, so it outlives the launcher safely; the ChildProcess must stay valid
/// after its launcher and backend went (wb::sdl3's does).
std::unique_ptr<LspTransport> stdioTransport(ProcessLauncher& launcher, const ProcessSpec& spec,
                                             std::string* error = nullptr);

/// @}

}  // namespace wb::code
