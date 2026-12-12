#include "preferred_account.hpp"
#include <cstdlib>
static void check(bool condition) { if (!condition) std::abort(); }
#include <set>
int main() {
    using eosio::interop::available_preferred_account;
    using eosio::interop::valid_account_prefix;
    static_assert(valid_account_prefix("i"));
    static_assert(valid_account_prefix("trx"));
    static_assert(valid_account_prefix("abcde123451"));
    static_assert(!valid_account_prefix("abcde1234512"));
    static_assert(!valid_account_prefix(""));
    static_assert(!valid_account_prefix("Sol"));
    static_assert(!valid_account_prefix("a.b"));
    static_assert(!valid_account_prefix("btc0"));
    std::set<std::string> occupied;
    auto exists = [&](const std::string& name) { return occupied.count(name) != 0; };
    check(available_preferred_account("hellotoworld", exists).value() == "hellotoworld");
    occupied.insert("hellotoworld");
    check(!available_preferred_account("hellotoworld", exists)); // submit-time race
    for (const auto& value : {"", "short", "other.suffix", "Uppercase123", "invalid00000", "toolong123451"})
        check(!available_preferred_account(value, exists));
    check(available_preferred_account("abcde1234512", exists).has_value());
}
