#include "preferred_account.hpp"
#include <cstdlib>
static void check(bool condition) { if (!condition) std::abort(); }
#include <set>
int main() {
    using eosio::interop::available_preferred_account;
    std::set<std::string> occupied;
    auto exists = [&](const std::string& name) { return occupied.count(name) != 0; };
    check(available_preferred_account("hellotoworld", exists).value() == "hellotoworld");
    occupied.insert("hellotoworld");
    check(!available_preferred_account("hellotoworld", exists)); // submit-time race
    for (const auto& value : {"", "short", "other.suffix", "Uppercase123", "invalid00000", "toolong123451"})
        check(!available_preferred_account(value, exists));
    check(available_preferred_account("abcde1234512", exists).has_value());
}
