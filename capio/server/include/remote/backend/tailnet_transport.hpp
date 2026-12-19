#ifndef CAPIO_SERVER_REMOTE_BACKEND_TAILNET_TRANSPORT_HPP
#define CAPIO_SERVER_REMOTE_BACKEND_TAILNET_TRANSPORT_HPP

#include <stdexcept>
#include <string>

/**
 * @class TailnetTransport
 * @brief The part of the tailnet backend that touches the network: where its connections come from.
 *
 * @section what What it does
 * It opens the stream connections that the tailnet backend sends its frames on: it listens for the
 * peers that dial this server, accepts them, and dials the peers that this server finds in the
 * tailnet. It knows nothing of CAPIO. Frames, the hello that tells the node names, the polling
 * thread, the queue of each peer and the rules that keep large simultaneous transfers from
 * deadlocking are all in TailnetBackend, which only needs connections that it can read(2),
 * write(2) and poll(2).
 *
 * @section why Why it is a class of its own
 * - **The network is only reached here.** The implementation used by the server,
 *   LibtailscaleTransport (tailnet_libtailscale.cpp), starts a userspace WireGuard node with
 *   libtailscale, enrolls it in Headscale (by pre-auth key, or by a URL that the user opens),
 *   and returns the sockets of that node. Nothing else in the backend depends on libtailscale,
 *   which is why the backend, and its tests, build without it (CAPIO_TAILNET_LIBTAILSCALE=OFF).
 * - **The backend can be tested alone.** The unit tests of the backend give it a transport whose
 *   connections are socket pairs inside the process, so that frames, malformed input, peers that
 *   leave and come back, and two servers that send each other large files at once run without
 *   Headscale, a network or Go. That is the only other implementation.
 *
 * Do not add another one to change how servers connect (that is a backend), or to hide a library
 * (that would be an adapter of the library, as LibtailscaleTransport is).
 *
 * @section contract Contract
 * - Every connection is a file descriptor on which read(2), write(2), poll(2) and close(2) work.
 *   The backend makes it non-blocking and closes it, and the listener, when it stops: the
 *   transport does not keep a descriptor that it handed out.
 * - listen() is called once, by the constructor of the backend. accept() is called by the thread
 *   that polls, while dial() and status() are called by the discovery service: an implementation
 *   must allow them at the same time.
 * - A failure of listen(), accept() or dial() is a negative return value, not an exception: the
 *   backend retries a failed dial at the next discovery. status() throws std::runtime_error.
 */
class TailnetTransport {
  public:
    virtual ~TailnetTransport() = default;

    /// @param port Port that every server of the tailnet listens on
    /// @return A listener that is readable when a connection can be accepted, or -1
    virtual int listen(unsigned int port) = 0;

    /// @return The connection accepted on @p listener, or -1
    virtual int accept(int listener) = 0;

    /// @param host Name of the peer in the tailnet
    /// @return A connection to @p host on @p port, or -1
    virtual int dial(const std::string &host, unsigned int port) = 0;

    /**
     * @return The status of the node of this server, as `GET /localapi/v0/status` of Tailscale
     * answers it, see Backend::status()
     * @throws std::runtime_error If it cannot be read, or the transport has no status (the
     * default: only a transport that joins a real tailnet has one).
     */
    virtual std::string status() { throw std::runtime_error("this transport has no status"); }
};

#endif // CAPIO_SERVER_REMOTE_BACKEND_TAILNET_TRANSPORT_HPP
