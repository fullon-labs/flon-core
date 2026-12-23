#pragma once

#include <fc/log/logger.hpp>
#include <boost/asio/deadline_timer.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <cerrno>
#include <filesystem>
#include <optional>
#include <cstdint>
#ifdef __linux__
#include <sys/xattr.h>
#endif
#include <system_error>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fc {

inline std::string to_string(const boost::asio::ip::tcp::endpoint& endpoint) {
   const auto& ip_addr        = endpoint.address();
   std::string ip_addr_string = ip_addr.to_string();
   if (ip_addr.is_v6()) {
      ip_addr_string = "[" + ip_addr_string + "]";
   }
   return ip_addr_string + ":" + std::to_string(endpoint.port());
}

inline std::pair<std::string, std::string> split_host_port(std::string_view endpoint) {
   std::string::size_type colon_pos = endpoint.rfind(':');
   if (colon_pos != std::string::npos) {
      auto port = endpoint.substr(colon_pos + 1);
      auto hostname =
            (endpoint[0] == '[' && colon_pos >= 2) ? endpoint.substr(1, colon_pos - 2) : endpoint.substr(0, colon_pos);
      return { std::string(hostname), std::string(port) };
   } else {
      return { std::string(endpoint), {} };
   }
}

template <typename Protocol>
struct listener_base;

template <>
struct listener_base<boost::asio::ip::tcp> {
   listener_base(const std::string&) {}
};

template <>
struct listener_base<boost::asio::local::stream_protocol> {
   std::filesystem::path path_;
   listener_base(const std::string& local_address) : path_(std::filesystem::absolute(local_address)) {}
   ~listener_base() {
      std::error_code ec;
      std::filesystem::remove(path_, ec);
   }
};

////////////////////////////////////////////////////////////////////////////////////////////////////
///
/// @brief fc::listener is template class to simplify the code for accepting new socket connections.
/// It can be used for both tcp or Unix socket connection.
///
/// @note Users should use fc::create_listener() instead, this class is the implementation
/// detail for fc::create_listener().
///
/////////////////////////////////////////////////////////////////////////////////////////////
template <typename Protocol, typename Executor, typename CreateSession>
struct listener : listener_base<Protocol>, std::enable_shared_from_this<listener<Protocol, Executor, CreateSession>> {
 private:
   typename Protocol::acceptor      acceptor_;
   boost::asio::deadline_timer      accept_error_timer_;
   boost::posix_time::time_duration accept_timeout_;
   logger&                          logger_;
   std::string                      extra_listening_log_info_;
   CreateSession                    create_session_;

 public:
   using endpoint_type = typename Protocol::endpoint;
   listener(Executor& executor, logger& logger, boost::posix_time::time_duration accept_timeout,
            const std::string& local_address, const endpoint_type& endpoint,
            const std::string& extra_listening_log_info, const CreateSession& create_session)
       : listener_base<Protocol>(local_address), acceptor_(executor, endpoint), accept_error_timer_(executor),
         accept_timeout_(accept_timeout), logger_(logger), extra_listening_log_info_(extra_listening_log_info),
         create_session_(create_session) {}

   const auto& acceptor() const { return acceptor_; }

   void do_accept() {
      acceptor_.async_accept([self = this->shared_from_this()](boost::system::error_code ec, auto&& peer_socket) {
         self->on_accept(ec, std::forward<decltype(peer_socket)>(peer_socket));
      });
   }

   template <typename Socket>
   void on_accept(boost::system::error_code ec, Socket&& socket) {
      if (!ec) {
         create_session_(std::forward<Socket>(socket));
         do_accept();
      } else if (ec == boost::system::errc::too_many_files_open) {
         // retry accept() after timeout to avoid cpu loop on accept
         fc_elog(logger_, "open file limit reached: not accepting new connections for next ${timeout}ms",
                 ("timeout", accept_timeout_.total_milliseconds()));
         accept_error_timer_.expires_from_now(accept_timeout_);
         accept_error_timer_.async_wait([self = this->shared_from_this()](boost::system::error_code ec) {
            if (!ec)
               self->do_accept();
         });
      } else if (int code = ec.value(); code == ENETDOWN || code == EPROTO || code == ENOPROTOOPT ||
                                        code == EHOSTDOWN || code == EHOSTUNREACH || code == EOPNOTSUPP ||
                                        code == ENETUNREACH
#ifdef ENONET
                                        || code == ENONET
#endif
#ifdef __APPLE__
                                        //guard against failure of asio's internal SO_NOSIGPIPE call after accept()
                                        || code == EINVAL
#endif
      ) {
         // according to https://man7.org/linux/man-pages/man2/accept.2.html, reliable application should
         // retry when these error codes are returned
         fc_wlog(logger_, "closing connection, accept error: ${m}", ("m", ec.message()));
         do_accept();
      } else {
         fc_elog(logger_, "Unrecoverable accept error, stop listening: ${m}", ("m", ec.message()));
      }
   }

   void log_listening(const endpoint_type& endpoint, const std::string& local_address) {
      std::string info;
      if constexpr (std::is_same_v<Protocol, boost::asio::ip::tcp>) {
         info = fc::to_string(endpoint) + " resolved from " + local_address;
      } else {
         info = "Unix socket " + local_address;
      }
      info += extra_listening_log_info_;
      fc_ilog(logger_, "start listening on ${info}", ("info", info));
   }
};

/// @brief create a stream-oriented socket listener which listens on the specified \c address and calls \c
/// create_session whenever a socket is accepted.
///
/// @details
/// This function is used for listening on TCP or Unix socket address and creating corresponding session  when the
/// socket is accepted.
///
/// For TCP socket, the address format can be <hostname>:port or <ipaddress>:port where the `:port` part  is mandatory.
/// If only the port is specified, all network interfaces are listened. The function can listen on multiple IP addresses
/// if the specified hostname is resolved to multiple IP addresses; in other words, it can create more than one
/// fc::listener objects. If port is not specified or none of the resolved address can be listened, an std::system_error
/// with std::errc::bad_address error code will be thrown.
///
/// For Unix sockets, the parent must be private unless a specific trusted group is configured. The
/// full normalized path is used so listener creation never changes the
/// process-wide current working directory.
///
/// The lifetime of the created listener objects is controlled by \c executor, the created objects will be destroyed
/// when \c executor.stop() is called.
///
/// @tparam Protocol either \c boost::asio::ip::tcp or \c boost::asio::local::stream_protocol
/// @throws std::system_error or boost::system::system_error
template <typename Protocol, typename Executor, typename CreateSession>
void create_listener(Executor& executor, logger& logger, boost::posix_time::time_duration accept_timeout,
                     const std::string& address, const std::string& extra_listening_log_info,
                     const CreateSession& create_session, std::optional<uint32_t> socket_gid = std::nullopt) {
   using tcp = boost::asio::ip::tcp;
   if constexpr (std::is_same_v<Protocol, tcp>) {
      auto [host, port] = split_host_port(address);
      if (port.empty()) {
         fc_elog(logger, "port is not specified for address ${addr}", ("addr", address));
         throw std::system_error(std::make_error_code(std::errc::bad_address));
      }

      boost::system::error_code ec;
      tcp::resolver             resolver(executor);
      auto                      endpoints = resolver.resolve(host, port, tcp::resolver::passive, ec);
      if (ec) {
         fc_elog(logger, "failed to resolve address: ${msg}", ("msg", ec.message()));
         throw std::system_error(ec);
      }

      int                          listened = 0;
      std::optional<tcp::endpoint> unspecified_ipv4_addr;
      bool                         has_unspecified_ipv6_only = false;

      auto create_listener = [&](const auto& endpoint) {
         const auto& ip_addr = endpoint.address();
         try {
            auto listener = std::make_shared<fc::listener<Protocol, Executor, CreateSession>>(
                  executor, logger, accept_timeout, address, endpoint, extra_listening_log_info, create_session);
            listener->log_listening(endpoint, address);
            listener->do_accept();
            ++listened;
            has_unspecified_ipv6_only = ip_addr.is_unspecified() && ip_addr.is_v6();
            if (has_unspecified_ipv6_only) {
               boost::asio::ip::v6_only option;
               listener->acceptor().get_option(option);
               has_unspecified_ipv6_only &= option.value();
            }

         } catch (boost::system::system_error& ex) {
            fc_wlog(logger, "unable to listen on ${ip_addr}:${port} resolved from ${address}: ${msg}",
                    ("ip_addr", ip_addr.to_string())("port", endpoint.port())("address", address)("msg", ex.what()));
         }
      };

      for (const auto& ep : endpoints) {
         const auto& endpoint = ep.endpoint();
         const auto& ip_addr  = endpoint.address();
         if (ip_addr.is_unspecified() && ip_addr.is_v4() && endpoints.size() > 1) {
            // it is an error to bind a socket to the same port for both ipv6 and ipv4 INADDR_ANY address when
            // the system has ipv4-mapped ipv6 enabled by default, we just skip the ipv4 for now.
            unspecified_ipv4_addr = endpoint;
            continue;
         }
         create_listener(endpoint);
      }

      if (unspecified_ipv4_addr.has_value() && has_unspecified_ipv6_only) {
         create_listener(*unspecified_ipv4_addr);
      }

      if (listened == 0) {
         fc_elog(logger, "none of the addresses resolved from ${addr} can be listened to", ("addr", address));
         throw std::system_error(std::make_error_code(std::errc::bad_address));
      }
   } else {
      using stream_protocol = boost::asio::local::stream_protocol;
      static_assert(std::is_same_v<Protocol, stream_protocol>);

      namespace fs       = std::filesystem;
      fs::path requested_path = fs::absolute(address).lexically_normal();
      const fs::path requested_parent = requested_path.parent_path();
      if (socket_gid && (!fs::exists(requested_parent) || fs::canonical(requested_parent) != requested_parent))
         throw std::system_error(std::make_error_code(std::errc::permission_denied),
                                 "shared socket requires a pre-created canonical directory");
      if (!fs::exists(requested_parent)) {
#ifndef _WIN32
         // Create the socket directory with its final mode. create_directories
         // followed by chmod leaves a window where another local user can
         // traverse the directory and race socket creation.
         if (::mkdir(requested_parent.c_str(), S_IRWXU) != 0 && errno != EEXIST) {
            const int mkdir_errno = errno;
            throw std::system_error(mkdir_errno, std::generic_category(),
                                    "unable to create private Unix socket directory " + requested_parent.string());
         }
#else
         fs::create_directory(requested_parent);
         fs::permissions(requested_parent, fs::perms::owner_all, fs::perm_options::replace);
#endif
      }
      const fs::path private_parent = fs::weakly_canonical(requested_path.parent_path());
      const fs::path sock_path = private_parent / requested_path.filename();

#ifndef _WIN32
      struct stat parent_stat {};
      if (::stat(private_parent.c_str(), &parent_stat) != 0) {
         const int stat_errno = errno;
         throw std::system_error(stat_errno, std::generic_category(),
                                 "unable to inspect Unix socket directory " + private_parent.string());
      }
      bool trusted = (parent_stat.st_mode & (S_IRWXG | S_IRWXO)) == 0;
      if (socket_gid) {
#ifdef __linux__
         // The mode's group bits can represent an ACL mask. Reject named users
         // and inherited ACLs rather than inadvertently granting extra access.
         const auto no_acl = [&](const char* name) {
            return ::getxattr(private_parent.c_str(), name, nullptr, 0) < 0 &&
                   (errno == ENODATA || errno == ENOTSUP);
         };
         trusted = *socket_gid != 0 && *socket_gid != UINT32_MAX &&
                   parent_stat.st_gid == *socket_gid && (parent_stat.st_mode & 07777) == 0710 &&
                   no_acl("system.posix_acl_access") && no_acl("system.posix_acl_default");
#else
         trusted = false;
#endif
      }
      if (!S_ISDIR(parent_stat.st_mode) || parent_stat.st_uid != ::geteuid() || !trusted)
         throw std::system_error(std::make_error_code(std::errc::permission_denied),
                                 "unsafe Unix socket directory " + private_parent.string());
#else
      if (socket_gid)
         throw std::system_error(std::make_error_code(std::errc::operation_not_supported));
      const auto parent_permissions = fs::status(private_parent).permissions();
      const auto unsafe_permissions = fs::perms::group_all | fs::perms::others_all;
      if ((parent_permissions & unsafe_permissions) != fs::perms::none) {
         fc_elog(logger,
                 "Refusing Unix socket ${addr}: parent directory ${parent} must not be accessible by group or others",
                 ("addr", sock_path.string())("parent", private_parent.string()));
         throw std::system_error(std::make_error_code(std::errc::permission_denied));
      }
#endif

      // Using the full path avoids the process-global chdir race. Paths longer
      // than the platform sockaddr_un limit fail explicitly during endpoint
      // construction instead of affecting unrelated relative file operations.
      stream_protocol::endpoint endpoint{ sock_path.string() };

      boost::system::error_code ec;
      if (socket_gid && fs::symlink_status(sock_path).type() != fs::file_type::not_found &&
          !fs::is_socket(fs::symlink_status(sock_path)))
         throw std::system_error(std::make_error_code(std::errc::file_exists), sock_path.string());
      stream_protocol::socket   test_socket(executor);
      test_socket.connect(endpoint, ec);

      // looks like a service is already running on that socket, don't touch it... fail out
      if (ec == boost::system::errc::success) {
         fc_elog(logger, "The unix socket path ${addr} is already in use", ("addr", address));
         throw std::system_error(std::make_error_code(std::errc::address_in_use));
      }
      else if (ec == boost::system::errc::connection_refused) {
         // socket exists but no one home, go ahead and remove it and continue on
         fs::remove(sock_path);
      }

      auto listener = std::make_shared<fc::listener<stream_protocol, Executor, CreateSession>>(
            executor, logger, accept_timeout, sock_path.string(), endpoint,
            extra_listening_log_info, create_session);
      // Unix-socket-only APIs may protect signing keys. Do not rely on the
      // process umask: restrict every HTTP Unix socket to its owner.
      fs::permissions(sock_path,
                      fs::perms::owner_read | fs::perms::owner_write,
                      fs::perm_options::replace);
#ifdef __linux__
      if (socket_gid) {
         if (::chown(sock_path.c_str(), static_cast<uid_t>(-1), *socket_gid) != 0 ||
             ::chmod(sock_path.c_str(), 0660) != 0)
            throw std::system_error(errno, std::generic_category(), "unable to share Unix socket");
      }
#endif
      listener->log_listening(endpoint, address);
      listener->do_accept();
   }
}
} // namespace fc
