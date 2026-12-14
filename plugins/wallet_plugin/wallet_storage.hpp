#pragma once
#include <cerrno>
#include <cstring>
#include <fc/exception/exception.hpp>
#include <fc/scoped_exit.hpp>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sqlite3.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace eosio::wallet::storage {
inline void io_check(bool ok, const char *operation) {
  if (!ok)
    throw std::system_error(errno, std::generic_category(), operation);
}
template <class Writer>
void replace(const std::filesystem::path &path, Writer write) {
  auto dir = std::filesystem::absolute(path).parent_path();
  auto tmp = (dir / ".fuwal-XXXXXX").string();
  int parent = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  io_check(parent >= 0, "open wallet directory");
  auto close_dir = fc::make_scoped_exit([&] { ::close(parent); });
  int fd = ::mkstemp(tmp.data()); // exclusive, mode 0600
  io_check(fd >= 0, "create wallet temporary file");
  auto clean = fc::make_scoped_exit([&] {
    if (fd >= 0)
      ::close(fd);
    ::unlink(tmp.c_str());
  });
  write(fd, tmp);
  io_check(::fsync(fd) == 0, "sync wallet");
#ifdef F_FULLFSYNC
  io_check(::fcntl(fd, F_FULLFSYNC) == 0, "flush wallet to stable storage");
#endif
  int rc = ::close(fd);
  fd = -1;
  io_check(rc == 0, "close wallet");
  io_check(::rename(tmp.c_str(), path.c_str()) == 0, "replace wallet");
  io_check(::fsync(parent) == 0, "sync wallet directory");
}
inline void save_json(const std::string &path, const std::string &data) {
  replace(path, [&](int fd, const auto &) {
    for (size_t pos = 0; pos < data.size();) {
      ssize_t n = ::write(fd, data.data() + pos, data.size() - pos);
      if (n < 0 && errno == EINTR)
        continue;
      io_check(n > 0, "write wallet");
      pos += n;
    }
  });
}
inline bool database_file(const std::string &path) {
  char header[16];
  return std::ifstream(path, std::ios::binary).read(header, 16) &&
         !std::memcmp(header, "SQLite format 3", 16);
}
class database {
  sqlite3 *db = nullptr;

public:
  database(const database &) = delete;
  explicit database(const std::string &path) {
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) !=
        SQLITE_OK) {
      sqlite3_close(db);
      FC_THROW("Cannot open wallet database");
    }
    try {
      exec("PRAGMA journal_mode=DELETE");
      exec("PRAGMA synchronous=EXTRA");
      exec("PRAGMA fullfsync=ON");
    } catch (...) {
      sqlite3_close(db);
      throw;
    }
  }
  ~database() { sqlite3_close(db); }
  void exec(const char *sql) {
    FC_ASSERT(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK,
              "Wallet database operation failed");
  }
  void put(const char *sql, const void *a, int as, const void *b = nullptr,
           int bs = 0) {
    sqlite3_stmt *s = nullptr;
    FC_ASSERT(sqlite3_prepare_v2(db, sql, -1, &s, nullptr) == SQLITE_OK);
    auto done = fc::make_scoped_exit([&] { sqlite3_finalize(s); });
    FC_ASSERT(sqlite3_bind_blob(s, 1, a, as, SQLITE_STATIC) == SQLITE_OK);
    if (b)
      FC_ASSERT(sqlite3_bind_blob(s, 2, b, bs, SQLITE_STATIC) == SQLITE_OK);
    FC_ASSERT(sqlite3_step(s) == SQLITE_DONE, "Wallet database write failed");
    FC_ASSERT(sqlite3_changes(db) == 1, "Wallet record not found");
  }
  std::vector<char> get(const char *sql, const void *key = nullptr,
                        int size = 0) {
    sqlite3_stmt *s = nullptr;
    FC_ASSERT(sqlite3_prepare_v2(db, sql, -1, &s, nullptr) == SQLITE_OK);
    auto done = fc::make_scoped_exit([&] { sqlite3_finalize(s); });
    if (key)
      FC_ASSERT(sqlite3_bind_blob(s, 1, key, size, SQLITE_STATIC) == SQLITE_OK);
    auto rc = sqlite3_step(s);
    if (rc == SQLITE_DONE)
      return {};
    FC_ASSERT(rc == SQLITE_ROW && sqlite3_column_bytes(s, 0) > 0);
    auto p = static_cast<const char *>(sqlite3_column_blob(s, 0));
    return {p, p + sqlite3_column_bytes(s, 0)};
  }
};
} // namespace eosio::wallet::storage
