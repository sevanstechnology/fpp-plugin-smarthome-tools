#pragma once

#include <cstdint>
#include <string>

// The crypto side of TPAP, the login TP-Link's newest Kasa and Tapo firmware
// uses (the KP125M on firmware 1.4, for one). Nothing here depends on FPP or
// the network; TapoClient.cpp does the HTTP side.
//
// Ported from kasa-rs (crates/kasa-core/src/crypto, MIT, Cole Mackenzie) and
// checked against python-kasa's TPAP work (python-kasa PR 1592). Where the two
// differ, w0's encoding in the transcript, this follows python-kasa: w0 is
// written at the full 32 bytes, leading zeros kept, as the Tapo app does.
//
// Login, all JSON POSTed to "/" on the device's TPAP port:
//   {"method":"login","params":{"sub_method":"discover"}}
//       -> result.tpap: tls, dac, pake, port
//   {"method":"login","params":{"sub_method":"pake_register", user_random, ...}}
//       -> dev_random, dev_salt, dev_share, iterations, cipher_suites,
//          encryption, extra_crypt (how the password is to be encoded)
//   {"method":"login","params":{"sub_method":"pake_share", user_share, user_confirm}}
//       -> dev_confirm, stok (session id), start_seq
// SPAKE2+ (RFC 9383 shape, P-256, PBKDF2-SHA256 for w0/w1, HKDF-SHA256 and
// HMAC-SHA256 for cipher suite 1) gives both sides a shared key. Requests then
// go to /stok=<stok>/ds as a 4-byte big-endian sequence number followed by
// AES-128-CCM ciphertext and its 16-byte tag; the nonce is a 12-byte base with
// its last four bytes replaced by that sequence number.
namespace tplink {
namespace tpap {

// The password value the device's pake_register asks for in extra_crypt
// {"type":"password_shadow","params":{"passwd_id":2}}: the SHA-1 of the
// password as lowercase hex. `sha1Raw` is the 20-byte digest.
std::string passwordShadow2(std::string const& sha1Raw);

// w0 and w1 (as 32-byte big-endian numbers mod the P-256 order) from PBKDF2.
bool deriveW0W1(std::string const& passcode, std::string const& salt, uint32_t iterations, std::string& w0,
                std::string& w1);

struct ShareResult {
    std::string userShare;    // 65-byte uncompressed point
    std::string userConfirm;  // what we send
    std::string devConfirm;   // what the device has to answer with
    std::string sharedKey;
};

// The client's side of SPAKE2+ for cipher suite 1 (P-256, SHA-256, HMAC). `x`
// is the 32-byte ephemeral secret, random when empty (tests pass a fixed one).
bool spake2pShare(std::string const& passcode, std::string const& salt, uint32_t iterations,
                  std::string const& userRandom, std::string const& devRandom, std::string const& devShare,
                  ShareResult& out, std::string* error = nullptr, std::string const& x = std::string());

// One session's AEAD state. `cipher` is what pake_register chose:
// aes_128_ccm, aes_256_ccm or chacha20_poly1305.
class SessionCipher {
public:
    // False from ok() when the cipher name is unknown.
    SessionCipher(std::string const& cipher, std::string const& sharedKey);
    bool ok() const { return m_kind != Kind::None; }

    // Ciphertext followed by the 16-byte tag (no sequence prefix).
    bool encrypt(std::string const& plain, uint32_t seq, std::string& out) const;
    // False when the tag does not check out.
    bool decrypt(std::string const& data, uint32_t seq, std::string& out) const;

    // A whole /ds request body: the big-endian sequence number, then encrypt().
    bool frame(std::string const& plain, uint32_t seq, std::string& out) const;
    // A whole /ds reply: reads its sequence number and decrypts the rest.
    bool unframe(std::string const& body, std::string& out) const;

private:
    enum class Kind { None, Aes128Ccm, Aes256Ccm, ChaCha20 };
    std::string nonce(uint32_t seq) const;

    Kind m_kind = Kind::None;
    std::string m_key;
    std::string m_baseNonce;  // 12 bytes
};

std::string hkdfSha256(std::string const& ikm, std::string const& salt, std::string const& info, size_t length);
std::string hmacSha256(std::string const& key, std::string const& data);
std::string hexOf(std::string const& bytes);

}  // namespace tpap
}  // namespace tplink
