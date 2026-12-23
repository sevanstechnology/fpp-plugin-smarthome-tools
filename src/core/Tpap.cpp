// SPAKE2+ and the session cipher of TP-Link's TPAP login, on OpenSSL. See
// Tpap.h for the exchange. Ported from kasa-rs (MIT, Cole Mackenzie).

#include "Tpap.h"

#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/obj_mac.h>
#include <openssl/rand.h>

#include <memory>
#include <vector>

namespace tplink {
namespace tpap {

namespace {

// The fixed M and N points for P-256 from RFC 9383, compressed.
unsigned char const kM[33] = { 0x02, 0x88, 0x6e, 0x2f, 0x97, 0xac, 0xe4, 0x6e, 0x55, 0xba, 0x9d,
                               0xd7, 0x24, 0x25, 0x79, 0xf2, 0x99, 0x3b, 0x64, 0xe1, 0x6e, 0xf3,
                               0xdc, 0xab, 0x95, 0xaf, 0xd4, 0x97, 0x33, 0x3d, 0x8f, 0xa1, 0x2f };
unsigned char const kN[33] = { 0x03, 0xd8, 0xbb, 0xd6, 0xc6, 0x39, 0xc6, 0x29, 0x37, 0xb0, 0x4d,
                               0x99, 0x7f, 0x38, 0xc3, 0x77, 0x07, 0x19, 0xc6, 0x29, 0xd7, 0x01,
                               0x4d, 0x49, 0xa2, 0x4b, 0x4f, 0x98, 0xba, 0xa1, 0x29, 0x2b, 0x49 };

char const kContextTag[] = "PAKE V1";

struct BnFree {
    void operator()(BIGNUM* b) const { BN_clear_free(b); }
};
struct CtxFree {
    void operator()(BN_CTX* c) const { BN_CTX_free(c); }
};
struct GroupFree {
    void operator()(EC_GROUP* g) const { EC_GROUP_free(g); }
};
struct PointFree {
    void operator()(EC_POINT* p) const { EC_POINT_clear_free(p); }
};
struct CipherCtxFree {
    void operator()(EVP_CIPHER_CTX* c) const { EVP_CIPHER_CTX_free(c); }
};
using Bn = std::unique_ptr<BIGNUM, BnFree>;
using Point = std::unique_ptr<EC_POINT, PointFree>;

bool fail(std::string* error, std::string const& message) {
    if (error != nullptr) {
        *error = message;
    }
    return false;
}

std::string encode(EC_GROUP const* g, EC_POINT const* p, BN_CTX* ctx) {
    unsigned char buf[65];
    size_t const n = EC_POINT_point2oct(g, p, POINT_CONVERSION_UNCOMPRESSED, buf, sizeof(buf), ctx);
    return std::string(reinterpret_cast<char const*>(buf), n);
}

std::string bnBytes(BIGNUM const* b, int length) {
    std::string out(static_cast<size_t>(length), '\0');
    BN_bn2binpad(b, reinterpret_cast<unsigned char*>(&out[0]), length);
    return out;
}

std::string len8le(std::string const& s) {
    std::string out(8, '\0');
    uint64_t n = s.size();
    for (int i = 0; i < 8; ++i) {
        out[i] = static_cast<char>((n >> (8 * i)) & 0xFF);
    }
    return out + s;
}

std::string sha256(std::string const& data) {
    unsigned char md[32];
    unsigned int len = 0;
    EVP_Digest(data.data(), data.size(), md, &len, EVP_sha256(), nullptr);
    return std::string(reinterpret_cast<char const*>(md), len);
}

// PBKDF2 output (80 bytes, 40 for each) reduced mod the group order.
bool deriveScalars(std::string const& passcode, std::string const& salt, uint32_t iterations, BIGNUM const* order,
                   BN_CTX* ctx, Bn& w0, Bn& w1) {
    unsigned char out[80];
    if (PKCS5_PBKDF2_HMAC(passcode.data(), static_cast<int>(passcode.size()),
                          reinterpret_cast<unsigned char const*>(salt.data()), static_cast<int>(salt.size()),
                          static_cast<int>(iterations), EVP_sha256(), sizeof(out), out) != 1) {
        return false;
    }
    Bn a(BN_bin2bn(out, 40, nullptr));
    Bn b(BN_bin2bn(out + 40, 40, nullptr));
    OPENSSL_cleanse(out, sizeof(out));
    w0.reset(BN_new());
    w1.reset(BN_new());
    return a && b && w0 && w1 && BN_nnmod(w0.get(), a.get(), order, ctx) == 1 &&
           BN_nnmod(w1.get(), b.get(), order, ctx) == 1;
}

}  // namespace

std::string hexOf(std::string const& bytes) {
    static char const digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        out += digits[c >> 4];
        out += digits[c & 0x0F];
    }
    return out;
}

std::string passwordShadow2(std::string const& sha1Raw) { return hexOf(sha1Raw); }

std::string hmacSha256(std::string const& key, std::string const& data) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), reinterpret_cast<unsigned char const*>(data.data()),
         data.size(), md, &len);
    return std::string(reinterpret_cast<char const*>(md), len);
}

std::string hkdfSha256(std::string const& ikm, std::string const& salt, std::string const& info, size_t length) {
    // RFC 5869: no salt means a hash-length string of zeros.
    std::string const prk = hmacSha256(salt.empty() ? std::string(32, '\0') : salt, ikm);
    std::string out, t;
    for (unsigned char i = 1; out.size() < length; ++i) {
        t = hmacSha256(prk, t + info + std::string(1, static_cast<char>(i)));
        out += t;
    }
    out.resize(length);
    return out;
}

bool deriveW0W1(std::string const& passcode, std::string const& salt, uint32_t iterations, std::string& w0,
                std::string& w1) {
    std::unique_ptr<EC_GROUP, GroupFree> group(EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1));
    std::unique_ptr<BN_CTX, CtxFree> ctx(BN_CTX_new());
    if (!group || !ctx) {
        return false;
    }
    Bn a, b;
    if (!deriveScalars(passcode, salt, iterations, EC_GROUP_get0_order(group.get()), ctx.get(), a, b)) {
        return false;
    }
    w0 = bnBytes(a.get(), 32);
    w1 = bnBytes(b.get(), 32);
    return true;
}

bool spake2pShare(std::string const& passcode, std::string const& salt, uint32_t iterations,
                  std::string const& userRandom, std::string const& devRandom, std::string const& devShare,
                  ShareResult& out, std::string* error, std::string const& fixedX) {
    std::unique_ptr<EC_GROUP, GroupFree> group(EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1));
    std::unique_ptr<BN_CTX, CtxFree> ctx(BN_CTX_new());
    if (!group || !ctx) {
        return fail(error, "OpenSSL has no P-256");
    }
    EC_GROUP const* g = group.get();
    BN_CTX* c = ctx.get();
    BIGNUM const* order = EC_GROUP_get0_order(g);

    Point m(EC_POINT_new(g)), n(EC_POINT_new(g)), y(EC_POINT_new(g));
    if (!m || !n || !y || EC_POINT_oct2point(g, m.get(), kM, sizeof(kM), c) != 1 ||
        EC_POINT_oct2point(g, n.get(), kN, sizeof(kN), c) != 1) {
        return fail(error, "could not set up the SPAKE2+ points");
    }
    // oct2point checks the point is on the curve.
    if (EC_POINT_oct2point(g, y.get(), reinterpret_cast<unsigned char const*>(devShare.data()), devShare.size(), c) !=
            1 ||
        EC_POINT_is_at_infinity(g, y.get())) {
        return fail(error, "the device's SPAKE2+ share is not a valid P-256 point");
    }

    Bn w0, h;
    if (!deriveScalars(passcode, salt, iterations, order, c, w0, h)) {
        return fail(error, "PBKDF2 failed");
    }

    Bn x(BN_new());
    if (!x) {
        return fail(error, "out of memory");
    }
    if (!fixedX.empty()) {
        BN_bin2bn(reinterpret_cast<unsigned char const*>(fixedX.data()), static_cast<int>(fixedX.size()), x.get());
    } else {
        do {
            if (BN_priv_rand_range(x.get(), order) != 1) {
                return fail(error, "no random numbers");
            }
        } while (BN_is_zero(x.get()));
    }

    // Our share X = x*G + w0*M.
    Point share(EC_POINT_new(g));
    if (!share || EC_POINT_mul(g, share.get(), x.get(), m.get(), w0.get(), c) != 1) {
        return fail(error, "SPAKE2+ share failed");
    }
    // R' = Y - w0*N, then Z = x*R' and V = h*R'.
    Point t(EC_POINT_new(g)), r(EC_POINT_new(g)), z(EC_POINT_new(g)), v(EC_POINT_new(g));
    if (!t || !r || !z || !v || EC_POINT_mul(g, t.get(), nullptr, n.get(), w0.get(), c) != 1 ||
        EC_POINT_invert(g, t.get(), c) != 1 || EC_POINT_add(g, r.get(), y.get(), t.get(), c) != 1 ||
        EC_POINT_mul(g, z.get(), nullptr, r.get(), x.get(), c) != 1 ||
        EC_POINT_mul(g, v.get(), nullptr, r.get(), h.get(), c) != 1) {
        return fail(error, "SPAKE2+ point arithmetic failed");
    }
    if (EC_POINT_is_at_infinity(g, z.get()) || EC_POINT_is_at_infinity(g, v.get())) {
        return fail(error, "the device's SPAKE2+ share is not usable");
    }

    std::string const l = encode(g, share.get(), c);
    std::string const rEnc = encode(g, y.get(), c);
    std::string const context = sha256(std::string(kContextTag) + userRandom + devRandom);
    std::string const transcript = len8le(context) + len8le("") + len8le("") + len8le(encode(g, m.get(), c)) +
                                   len8le(encode(g, n.get(), c)) + len8le(l) + len8le(rEnc) +
                                   len8le(encode(g, z.get(), c)) + len8le(encode(g, v.get(), c)) +
                                   len8le(bnBytes(w0.get(), 32));
    std::string const kMain = sha256(transcript);
    std::string const keys = hkdfSha256(kMain, "", "ConfirmationKeys", 64);

    out.userShare = l;
    out.userConfirm = hmacSha256(keys.substr(0, 32), rEnc);
    out.devConfirm = hmacSha256(keys.substr(32, 32), l);
    out.sharedKey = hkdfSha256(kMain, "", "SharedKey", 32);
    return true;
}

SessionCipher::SessionCipher(std::string const& cipher, std::string const& sharedKey) {
    std::string name;
    for (char ch : cipher) {
        name += ch == '-' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    std::string label;
    size_t keyLength = 0;
    if (name == "aes_128_ccm") {
        m_kind = Kind::Aes128Ccm;
        label = "aes128";
        keyLength = 16;
    } else if (name == "aes_256_ccm") {
        m_kind = Kind::Aes256Ccm;
        label = "aes256";
        keyLength = 32;
    } else if (name == "chacha20_poly1305") {
        m_kind = Kind::ChaCha20;
        label = "chacha20";
        keyLength = 32;
    } else {
        return;
    }
    // Always HKDF-SHA256, whatever the SPAKE2+ suite (as python-kasa does).
    m_key = hkdfSha256(sharedKey, "tp-kdf-salt-" + label + "-key", "tp-kdf-info-" + label + "-key", keyLength);
    m_baseNonce = hkdfSha256(sharedKey, "tp-kdf-salt-" + label + "-iv", "tp-kdf-info-" + label + "-iv", 12);
}

std::string SessionCipher::nonce(uint32_t seq) const {
    std::string n = m_baseNonce;
    for (int i = 0; i < 4; ++i) {
        n[8 + i] = static_cast<char>((seq >> (24 - 8 * i)) & 0xFF);
    }
    return n;
}

bool SessionCipher::encrypt(std::string const& plain, uint32_t seq, std::string& out) const {
    if (!ok()) {
        return false;
    }
    std::unique_ptr<EVP_CIPHER_CTX, CipherCtxFree> ctx(EVP_CIPHER_CTX_new());
    if (!ctx) {
        return false;
    }
    std::string const iv = nonce(seq);
    auto const* key = reinterpret_cast<unsigned char const*>(m_key.data());
    auto const* ivp = reinterpret_cast<unsigned char const*>(iv.data());
    auto const* in = reinterpret_cast<unsigned char const*>(plain.data());
    std::vector<unsigned char> buf(plain.size() + 16);
    int len = 0, total = 0;
    EVP_CIPHER_CTX* c = ctx.get();
    if (m_kind == Kind::ChaCha20) {
        if (EVP_EncryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) != 1 ||
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
            EVP_EncryptInit_ex(c, nullptr, nullptr, key, ivp) != 1 ||
            EVP_EncryptUpdate(c, buf.data(), &len, in, static_cast<int>(plain.size())) != 1) {
            return false;
        }
        total = len;
        if (EVP_EncryptFinal_ex(c, buf.data() + total, &len) != 1) {
            return false;
        }
        total += len;
    } else {
        EVP_CIPHER const* type = m_kind == Kind::Aes128Ccm ? EVP_aes_128_ccm() : EVP_aes_256_ccm();
        if (EVP_EncryptInit_ex(c, type, nullptr, nullptr, nullptr) != 1 ||
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, nullptr) != 1 ||
            EVP_EncryptInit_ex(c, nullptr, nullptr, key, ivp) != 1 ||
            EVP_EncryptUpdate(c, nullptr, &len, nullptr, static_cast<int>(plain.size())) != 1 ||
            EVP_EncryptUpdate(c, buf.data(), &len, in, static_cast<int>(plain.size())) != 1) {
            return false;
        }
        total = len;
        if (EVP_EncryptFinal_ex(c, buf.data() + total, &len) != 1) {
            return false;
        }
        total += len;
    }
    if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, buf.data() + total) != 1) {
        return false;
    }
    out.assign(reinterpret_cast<char const*>(buf.data()), static_cast<size_t>(total) + 16);
    return true;
}

bool SessionCipher::decrypt(std::string const& data, uint32_t seq, std::string& out) const {
    if (!ok() || data.size() < 16) {
        return false;
    }
    std::unique_ptr<EVP_CIPHER_CTX, CipherCtxFree> ctx(EVP_CIPHER_CTX_new());
    if (!ctx) {
        return false;
    }
    size_t const ctLength = data.size() - 16;
    std::string tag = data.substr(ctLength);
    std::string const iv = nonce(seq);
    auto const* key = reinterpret_cast<unsigned char const*>(m_key.data());
    auto const* ivp = reinterpret_cast<unsigned char const*>(iv.data());
    auto const* in = reinterpret_cast<unsigned char const*>(data.data());
    std::vector<unsigned char> buf(ctLength + 16);
    int len = 0;
    EVP_CIPHER_CTX* c = ctx.get();
    if (m_kind == Kind::ChaCha20) {
        if (EVP_DecryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) != 1 ||
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
            EVP_DecryptInit_ex(c, nullptr, nullptr, key, ivp) != 1 ||
            EVP_DecryptUpdate(c, buf.data(), &len, in, static_cast<int>(ctLength)) != 1 ||
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, &tag[0]) != 1) {
            return false;
        }
        int total = len;
        if (EVP_DecryptFinal_ex(c, buf.data() + total, &len) != 1) {
            return false;
        }
        total += len;
        out.assign(reinterpret_cast<char const*>(buf.data()), static_cast<size_t>(total));
        return true;
    }
    EVP_CIPHER const* type = m_kind == Kind::Aes128Ccm ? EVP_aes_128_ccm() : EVP_aes_256_ccm();
    // CCM checks the tag in the one DecryptUpdate that carries the data.
    if (EVP_DecryptInit_ex(c, type, nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, &tag[0]) != 1 ||
        EVP_DecryptInit_ex(c, nullptr, nullptr, key, ivp) != 1 ||
        EVP_DecryptUpdate(c, nullptr, &len, nullptr, static_cast<int>(ctLength)) != 1 ||
        EVP_DecryptUpdate(c, buf.data(), &len, in, static_cast<int>(ctLength)) <= 0) {
        return false;
    }
    out.assign(reinterpret_cast<char const*>(buf.data()), static_cast<size_t>(len));
    return true;
}

bool SessionCipher::frame(std::string const& plain, uint32_t seq, std::string& out) const {
    std::string body;
    if (!encrypt(plain, seq, body)) {
        return false;
    }
    out.assign(4, '\0');
    for (int i = 0; i < 4; ++i) {
        out[i] = static_cast<char>((seq >> (24 - 8 * i)) & 0xFF);
    }
    out += body;
    return true;
}

bool SessionCipher::unframe(std::string const& body, std::string& out) const {
    if (body.size() < 4 + 16) {
        return false;
    }
    uint32_t seq = 0;
    for (int i = 0; i < 4; ++i) {
        seq = (seq << 8) | static_cast<unsigned char>(body[i]);
    }
    return decrypt(body.substr(4), seq, out);
}

}  // namespace tpap
}  // namespace tplink
