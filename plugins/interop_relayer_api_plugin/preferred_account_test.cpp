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
    using eosio::interop::account_name_material;
    using eosio::interop::available_account_window;
    using eosio::interop::address_name_material;
    const auto btc = account_name_material(address_name_material("btc", "1Ab0cdefghijk"));
    check(btc == "abcdefghijk");
    check(available_account_window("btc", btc, exists).value() == "btcabcdefghi");
    occupied.insert("btcabcdefghi");
    check(available_account_window("btc", btc, exists).value() == "btcbcdefghij");
    const auto arm = account_name_material("abcde.12345f");
    occupied.insert("armabcde1234");
    check(available_account_window("arm", arm, exists).value() == "armbcde12345");
    check(!available_account_window("arm", "short", exists));
    check(address_name_material("taproot", "taproot:" + std::string(64, '0')) == std::string(52, 'q'));
    check(address_name_material("taproot", "taproot:" + std::string(64, 'f')) == std::string(51, 'l') + 's');
    check(address_name_material("taproot", "taproot:" + std::string(64, 'g')).empty());
    const auto evm = account_name_material(address_name_material("eth", "0x001A2B3C4D5E6789F"));
    check(evm == "1a2b3c4d5ef");
    check(available_account_window("eth", evm, exists).value() == "eth1a2b3c4d5");
    occupied.insert("eth1a2b3c4d5");
    check(available_account_window("eth", evm, exists).value() == "etha2b3c4d5e");
    check(address_name_material("solana", "G5tHvc1") == "G5tHvc1");
    check(address_name_material("ton", "-1:abcdef") == "abcdef");
    const auto tron = account_name_material(address_name_material("tron", "TAbC12345Def"));
    check(available_account_window("trx", tron, exists).value() == "trxabc12345d");
    check(address_name_material("solana", "TAbC12345Def") == "TAbC12345Def");
    const auto regtest = address_name_material("btc", "bcrt1q2xffu6f0njur6w0dmmdkt4tm3v2c0dvknx8dd3");
    check(regtest == "2xffu6f0njur6w0dmmdkt4tm3v2c0dvk");
    check(available_account_window("btc", account_name_material(regtest), exists).value() == "btc2xffufnju");
}
