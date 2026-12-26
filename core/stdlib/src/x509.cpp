#include "crypto_asymmetric.hpp"
#include "big_uint256.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <ctime>
#include <stdexcept>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

struct Slice {
    size_t begin = 0;
    size_t end = 0;
    size_t size() const { return end >= begin ? end - begin : 0; }
};

struct DerReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;

    DerReader() = default;
    DerReader(const uint8_t* d, size_t s, size_t p = 0) : data(d), size(s), pos(p) {}

    bool done() const { return pos >= size; }

    bool readTlv(uint8_t expectedTag, Slice& content, bool allowAny = false) {
        if (pos >= size) return false;
        size_t start = pos;
        uint8_t tag = data[pos++];
        if (!allowAny && tag != expectedTag) return false;
        if (pos >= size) return false;
        uint8_t first = data[pos++];
        size_t length = 0;
        if ((first & 0x80u) == 0) {
            length = first;
        } else {
            size_t count = first & 0x7Fu;
            if (count == 0 || count > 4 || count > size - pos) return false;
            if (data[pos] == 0) return false;
            for (size_t i = 0; i < count; ++i) {
                length = (length << 8) | data[pos++];
            }
        }
        if (length > size - pos) return false;
        content.begin = pos;
        content.end = pos + length;
        pos += length;
        (void)start;
        return true;
    }

    bool peekTag(uint8_t& tag) const {
        if (pos >= size) return false;
        tag = data[pos];
        return true;
    }

    bool readRawTlv(Slice& raw) {
        size_t start = pos;
        Slice content;
        if (!readTlv(0, content, true)) return false;
        raw = {start, pos};
        return true;
    }

    bool readOid(std::string& dotted) {
        Slice c;
        if (!readTlv(0x06, c) || c.size() == 0 || c.size() > 32) return false;
        dotted.clear();
        size_t i = 0;
        uint64_t value = 0;
        while (i < c.size()) {
            uint64_t part = 0;
            int octets = 0;
            do {
                if (i >= c.size() || octets++ >= 5) return false;
                uint8_t b = data[c.begin + i++];
                part = (part << 7) | (b & 0x7Fu);
                if (part > 0x7FFFFFFFull) return false;
                if ((b & 0x80u) == 0) break;
            } while (true);
            if (dotted.empty()) {
                uint64_t first = part;
                if (part >= 80) {
                    first = 2;
                    value = part - 80;
                } else if (part >= 40) {
                    first = 1;
                    value = part - 40;
                } else {
                    first = 0;
                    value = part;
                }
                dotted = std::to_string(first) + "." + std::to_string(value);
            } else {
                dotted += "." + std::to_string(part);
            }
        }
        return true;
    }

    bool readOidRaw(std::string& raw) {
        size_t start = pos;
        Slice c;
        if (!readTlv(0x06, c) || c.size() == 0 || c.size() > 32) return false;
        raw.assign(reinterpret_cast<const char*>(data + start), pos - start);
        return true;
    }
};

std::string rawFromSlice(const DerReader& r, Slice s) {
    return std::string(reinterpret_cast<const char*>(r.data + s.begin), s.size());
}

std::string textFromSlice(const DerReader& r, Slice s) {
    return std::string(reinterpret_cast<const char*>(r.data + s.begin), s.size());
}

bool isAsciiText(const std::string& s) {
    for (unsigned char c : s) {
        if (c == 0 || c < 0x20 || c > 0x7e) return false;
    }
    return true;
}

bool parseTime(const DerReader& r, Slice s, int64_t& out) {
    std::string t = textFromSlice(r, s);
    bool generalized = t.size() == 15 && t.back() == 'Z';
    bool utc = t.size() == 13 && t.back() == 'Z';
    if (!generalized && !utc) return false;
    for (size_t i = 0; i + 1 < t.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(t[i]))) return false;
    }
    int year = generalized ? std::stoi(t.substr(0, 4)) : std::stoi(t.substr(0, 2));
    if (utc) year += year >= 50 ? 1900 : 2000;
    int month = std::stoi(t.substr(generalized ? 4 : 2, 2));
    int day = std::stoi(t.substr(generalized ? 6 : 4, 2));
    int hour = std::stoi(t.substr(generalized ? 8 : 6, 2));
    int minute = std::stoi(t.substr(generalized ? 10 : 8, 2));
    int second = std::stoi(t.substr(generalized ? 12 : 10, 2));
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) {
        return false;
    }
    static const int daysInMonth[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int maxDay = daysInMonth[month];
    bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    if (month == 2 && leap) maxDay = 29;
    if (day > maxDay) return false;
    int y = year;
    unsigned m = static_cast<unsigned>(month);
    if (m <= 2) --y;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = static_cast<unsigned>(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3u : 9u)) + 2) / 5 + static_cast<unsigned>(day) - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
    out = days * 86400 + hour * 3600 + minute * 60 + second;
    return true;
}

bool parseAlgorithm(DerReader& r, std::string& algOid, std::vector<uint8_t>& params,
                    size_t& endOffset) {
    Slice seq;
    if (!r.readTlv(0x30, seq)) return false;
    DerReader inner(r.data, seq.end, seq.begin);
    if (!inner.readOid(algOid)) return false;
    params.clear();
    if (!inner.done()) {
        Slice p;
        if (!inner.readTlv(0, p, true)) return false;
        params.assign(r.data + p.begin, r.data + p.end);
    }
    endOffset = seq.end;
    return inner.pos == seq.end;
}

bool parseSpki(const DerReader& r, Slice spki, std::string& keyAlg, std::string& keyBytes) {
    DerReader body(r.data, spki.end, spki.begin);
    Slice algSeq;
    if (!body.readTlv(0x30, algSeq)) return false;
    DerReader alg(r.data, algSeq.end, algSeq.begin);
    std::string oid;
    if (!alg.readOid(oid)) return false;
    if (oid == "1.2.840.10045.2.1") {
        std::string curve;
        if (!alg.readOid(curve) || curve != "1.2.840.10045.3.1.7") return false;
        Slice bits;
        if (!body.readTlv(0x03, bits) || bits.size() < 2) return false;
        uint8_t unused = r.data[bits.begin];
        size_t len = bits.size() - 1;
        if (unused != 0 || len != 65 || r.data[bits.begin + 1] != 0x04) return false;
        keyAlg = "p256";
        keyBytes.assign(reinterpret_cast<const char*>(r.data + bits.begin + 1), len);
        return true;
    }
    if (oid == "1.3.101.112") {
        Slice bits;
        if (!body.readTlv(0x03, bits) || bits.size() != 33 || r.data[bits.begin] != 0) return false;
        keyAlg = "ed25519";
        keyBytes.assign(reinterpret_cast<const char*>(r.data + bits.begin + 1), 32);
        return true;
    }
    return false;
}

bool parseDerIntSmall(const DerReader& r, const Slice& s, int64_t& out) {
    if (s.size() == 0 || s.size() > 4) return false;
    if ((r.data[s.begin] & 0x80u) != 0) return false;
    uint64_t value = 0;
    for (size_t i = s.begin; i < s.end; ++i) value = (value << 8) | r.data[i];
    out = static_cast<int64_t>(value);
    return true;
}

bool parseNameCommonName(const DerReader& r, Slice nameSlice, std::string& cn) {
    DerReader name(r.data, nameSlice.end, nameSlice.begin);
    DerReader seq(r.data, nameSlice.end, nameSlice.begin);
    Slice outer;
    if (!seq.readTlv(0x30, outer)) return false;
    DerReader rdnReader(r.data, outer.end, outer.begin);
    while (!rdnReader.done()) {
        Slice rdn;
        if (!rdnReader.readTlv(0x31, rdn)) return false;
        DerReader sets(r.data, rdn.end, rdn.begin);
        while (!sets.done()) {
            Slice atv;
            if (!sets.readTlv(0x30, atv)) return false;
            DerReader vals(r.data, atv.end, atv.begin);
            std::string oid;
            if (!vals.readOid(oid)) return false;
            Slice value;
            uint8_t tag = 0;
            if (!vals.peekTag(tag)) return false;
            if (!vals.readTlv(tag, value) || vals.pos != atv.end) return false;
            if (oid == "2.5.4.3") {
                cn = textFromSlice(r, value);
                if (!isAsciiText(cn) || cn.size() > 256) return false;
            }
        }
    }
    (void)name;
    return true;
}

bool parseGeneralNames(const DerReader& r, Slice extValue, std::vector<std::string>& names) {
    DerReader outer(r.data, extValue.end, extValue.begin);
    Slice seq;
    if (!outer.readTlv(0x30, seq) || outer.pos != extValue.end) return false;
    DerReader list(r.data, seq.end, seq.begin);
    while (!list.done()) {
        Slice entry;
        uint8_t tag = 0;
        if (!list.peekTag(tag)) return false;
        if (!list.readTlv(tag, entry)) return false;
        if (tag == 0x82) {
            std::string name = textFromSlice(r, entry);
            if (!isAsciiText(name) || name.empty() || name.size() > 253) return false;
            names.push_back(name);
            if (names.size() > 64) return false;
        }
    }
    return true;
}

bool parseExtensions(const DerReader& r, Slice extWrapper, X509Certificate& cert, std::string& error) {
    DerReader wrapper(r.data, extWrapper.end, extWrapper.begin);
    Slice seq;
    if (!wrapper.readTlv(0x30, seq) || !wrapper.done()) return false;
    DerReader list(r.data, seq.end, seq.begin);
    bool hasBasic = false;
    bool hasKeyUsage = false;
    while (!list.done()) {
        Slice ext;
        if (!list.readTlv(0x30, ext)) return false;
        DerReader er(r.data, ext.end, ext.begin);
        std::string oid;
        if (!er.readOid(oid)) return false;
        bool critical = false;
        uint8_t tag = 0;
        if (!er.peekTag(tag)) return false;
        if (tag == 0x01) {
            Slice boolean;
            if (!er.readTlv(0x01, boolean) || boolean.size() != 1) return false;
            critical = r.data[boolean.begin] != 0;
        }
        Slice value;
        if (!er.readTlv(0x04, value) || !er.done()) return false;
        if (oid == "2.5.29.17") {
            if (!parseGeneralNames(r, value, cert.dnsNames)) return false;
        } else if (oid == "2.5.29.19") {
            DerReader br(r.data, value.end, value.begin);
            Slice bc;
            if (!br.readTlv(0x30, bc) || !br.done()) return false;
            DerReader b(br.data, bc.end, bc.begin);
            cert.isCA = false;
            cert.pathLen = -1;
            if (!b.done()) {
                uint8_t bt = 0;
                b.peekTag(bt);
                if (bt == 0x01) {
                    Slice boolVal;
                    if (!b.readTlv(0x01, boolVal) || boolVal.size() != 1) return false;
                    cert.isCA = r.data[boolVal.begin] != 0;
                }
                if (!b.done()) {
                    Slice pathInt;
                    if (!b.readTlv(0x02, pathInt)) return false;
                    int64_t pl = -1;
                    if (!parseDerIntSmall(r, pathInt, pl) || pl < 0 || pl > 64) return false;
                    cert.pathLen = pl;
                }
            }
            hasBasic = true;
        } else if (oid == "2.5.29.15") {
            DerReader kr(r.data, value.end, value.begin);
            Slice bits;
            if (!kr.readTlv(0x03, bits) || !kr.done() || bits.size() < 2) return false;
            uint8_t unused = r.data[bits.begin];
            if (unused > 7 || bits.size() - 1 > 4) return false;
            uint8_t first = r.data[bits.begin + 1];
            cert.keyUsageBits = 0;
            for (int bit = 0; bit < 8; ++bit) {
                if ((first & (0x80u >> bit)) != 0) cert.keyUsageBits |= (1u << bit);
            }
            if (bits.size() > 2) cert.keyUsageBits |= (1u << 8);
            cert.hasKeyUsage = true;
            hasKeyUsage = true;
        } else if (oid == "2.5.29.37") {
            DerReader eku(r.data, value.end, value.begin);
            Slice seq2;
            if (!eku.readTlv(0x30, seq2) || !eku.done()) return false;
            DerReader eid(r.data, seq2.end, seq2.begin);
            cert.hasExtendedKeyUsage = true;
            while (!eid.done()) {
                std::string pOid;
                if (!eid.readOid(pOid)) return false;
                if (pOid == "1.3.6.1.5.5.7.3.1") cert.serverAuth = true;
                if (pOid == "1.3.6.1.5.5.7.3.2") cert.clientAuth = true;
            }
        } else if (oid == "2.5.29.14" || oid == "2.5.29.35" || oid == "2.5.29.32") {
            // Recognized optional extension, ignored for validation.
        } else if (critical) {
            error = "Unsupported critical X.509 extension: " + oid;
            return false;
        }
    }
    (void)hasBasic;
    (void)hasKeyUsage;
    return true;
}

std::string signatureAlgorithmName(const std::string& oid) {
    if (oid == "1.2.840.10045.4.3.2") return "p256-sha256";
    if (oid == "1.3.101.112") return "ed25519";
    return "";
}

std::string toLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool hostnameMatches(const std::string& pattern, const std::string& host) {
    std::string p = toLower(pattern);
    std::string h = toLower(host);
    if (!h.empty() && h.back() == '.') h.pop_back();
    if (p == h) return true;
    if (p.size() >= 3 && p[0] == '*' && p[1] == '.') {
        std::string suffix = p.substr(1);
        if (h.size() > suffix.size() && h.compare(h.size() - suffix.size(), suffix.size(), suffix) == 0) {
            size_t labels = 0;
            for (char c : h) if (c == '.') ++labels;
            size_t suffixLabels = 0;
            for (char c : suffix) if (c == '.') ++suffixLabels;
            return labels == suffixLabels;
        }
    }
    return false;
}

} // namespace

bool cryptoSignatureVerify(const std::string& algorithm, const std::string& publicKey,
                           const std::string& message, const std::string& signature) {
    if (algorithm == "p256-sha256") return p256Verify(publicKey, message, signature);
    if (algorithm == "ed25519") return ed25519Verify(publicKey, message, signature);
    return false;
}

std::string cryptoSignatureSign(const std::string& algorithm, const std::string& privateKey,
                                const std::string& message) {
    if (algorithm == "p256-sha256") return p256Sign(privateKey, message);
    if (algorithm == "ed25519") return ed25519Sign(privateKey, message);
    throw std::runtime_error("Unsupported signature algorithm");
}

bool x509Parse(const std::string& der, X509Certificate& out, std::string& error) {
    error.clear();
    if (der.size() < 32 || der.size() > 65536) {
        error = "X.509 certificate size out of bounds";
        return false;
    }
    out = X509Certificate{};
    out.der = der;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(der.data());
    DerReader dataReader(data, der.size());
    DerReader top(data, der.size());
    Slice outer;
    if (!top.readTlv(0x30, outer) || top.pos != der.size()) {
        error = "Malformed X.509 certificate outer sequence";
        return false;
    }
    DerReader certR(data, outer.end, outer.begin);
    Slice tbsRaw;
    if (!certR.readRawTlv(tbsRaw)) {
        error = "Missing X.509 TBSCertificate";
        return false;
    }
    out.tbsDer.assign(der.data() + tbsRaw.begin, tbsRaw.size());
    Slice tbsContent{0, 0};
    DerReader tbsHeader(data, tbsRaw.end, tbsRaw.begin);
    if (!tbsHeader.readTlv(0x30, tbsContent)) {
        error = "Malformed X.509 TBSCertificate";
        return false;
    }
    size_t sigAlgEnd = 0;
    std::string sigAlgOid;
    std::vector<uint8_t> sigParams;
    if (!parseAlgorithm(certR, sigAlgOid, sigParams, sigAlgEnd)) {
        error = "Malformed X.509 signature algorithm";
        return false;
    }
    out.signatureAlgorithm = signatureAlgorithmName(sigAlgOid);
    if (out.signatureAlgorithm.empty()) {
        error = "Unsupported X.509 signature algorithm";
        return false;
    }
    Slice sigBits;
    if (!certR.readTlv(0x03, sigBits) || !certR.done() || sigBits.size() < 2 || data[sigBits.begin] != 0) {
        error = "Malformed X.509 signature value";
        return false;
    }
    out.signature.assign(reinterpret_cast<const char*>(data + sigBits.begin + 1), sigBits.size() - 1);

    DerReader tbs(data, tbsContent.end, tbsContent.begin);
    uint8_t tag = 0;
    if (!tbs.peekTag(tag)) return false;
    if (tag == 0xA0) {
        Slice versionWrapper;
        if (!tbs.readTlv(0xA0, versionWrapper)) return false;
        DerReader vr(data, versionWrapper.end, versionWrapper.begin);
        Slice versionInt;
        if (!vr.readTlv(0x02, versionInt) || versionInt.size() == 0 || !vr.done()) {
            error = "Malformed X.509 version";
            return false;
        }
    }
    Slice serial;
    if (!tbs.readTlv(0x02, serial) || serial.size() == 0 || serial.size() > 20) {
        error = "Malformed X.509 serial number";
        return false;
    }
    std::string tbsSigOid;
    std::vector<uint8_t> tbsSigParams;
    size_t ignoredEnd = 0;
    if (!parseAlgorithm(tbs, tbsSigOid, tbsSigParams, ignoredEnd)) {
        error = "Malformed X.509 TBSCertificate signature";
        return false;
    }
    Slice issuerRaw;
    if (!tbs.readRawTlv(issuerRaw)) {
        error = "Missing X.509 issuer";
        return false;
    }
    out.issuerDer.assign(der.data() + issuerRaw.begin, issuerRaw.size());
    Slice validity;
    if (!tbs.readTlv(0x30, validity)) {
        error = "Missing X.509 validity";
        return false;
    }
    {
        DerReader vr(data, validity.end, validity.begin);
        Slice notBefore;
        Slice notAfter;
        uint8_t nt = 0, na = 0;
        if (!vr.peekTag(nt) || !vr.readTlv(nt, notBefore) ||
            !vr.peekTag(na) || !vr.readTlv(na, notAfter)) {
            error = "Malformed X.509 validity";
            return false;
        }
        if ((nt != 0x17 && nt != 0x18) || (na != 0x17 && na != 0x18) ||
            !parseTime(dataReader, notBefore, out.notBefore) || !parseTime(dataReader, notAfter, out.notAfter) ||
            out.notAfter < out.notBefore) {
            error = "Invalid X.509 validity period";
            return false;
        }
    }
    Slice subjectRaw;
    if (!tbs.readRawTlv(subjectRaw)) {
        error = "Missing X.509 subject";
        return false;
    }
    out.subjectDer.assign(der.data() + subjectRaw.begin, subjectRaw.size());
    if (!parseNameCommonName(dataReader, subjectRaw, out.commonName)) {
        error = "Malformed X.509 subject";
        return false;
    }
    Slice spki;
    if (!tbs.readTlv(0x30, spki) ||
        !parseSpki(dataReader, spki, out.publicKeyAlgorithm, out.publicKey)) {
        error = "Unsupported or malformed X.509 public key";
        return false;
    }
    while (!tbs.done()) {
        uint8_t nextTag = 0;
        if (!tbs.peekTag(nextTag)) break;
        if (nextTag == 0x81 || nextTag == 0x82) {
            Slice ignored;
            if (!tbs.readTlv(nextTag, ignored)) {
                error = "Malformed X.509 unique identifier";
                return false;
            }
            continue;
        }
        if (nextTag == 0xA3) {
            Slice wrapper;
            if (!tbs.readTlv(0xA3, wrapper) ||
                !parseExtensions(dataReader, wrapper, out, error)) {
                if (error.empty()) error = "Malformed X.509 extensions";
                return false;
            }
            continue;
        }
        error = "Unexpected trailing X.509 TBSCertificate field";
        return false;
    }
    return true;
}

bool x509CheckHostname(const X509Certificate& cert, const std::string& hostname) {
    if (hostname.empty()) return true;
    if (!cert.dnsNames.empty()) {
        for (const std::string& name : cert.dnsNames) {
            if (hostnameMatches(name, hostname)) return true;
        }
        return false;
    }
    return !cert.commonName.empty() && hostnameMatches(cert.commonName, hostname);
}

bool x509CheckValidity(const X509Certificate& cert, int64_t unixTime) {
    return unixTime >= cert.notBefore && unixTime <= cert.notAfter;
}

bool x509VerifySignature(const X509Certificate& child, const X509Certificate& issuer) {
    return cryptoSignatureVerify(child.signatureAlgorithm, issuer.publicKey,
                                 child.tbsDer, child.signature);
}

bool x509VerifyChain(const std::vector<std::string>& chainDer,
                     const std::vector<std::string>& rootsDer,
                     const std::string& hostname,
                     int64_t unixTime,
                     std::string& error) {
    error.clear();
    if (chainDer.empty() || chainDer.size() > 8) {
        error = "X.509 chain size out of bounds";
        return false;
    }
    std::vector<X509Certificate> intermediates;
    for (size_t i = 1; i < chainDer.size(); ++i) {
        X509Certificate cert;
        if (!x509Parse(chainDer[i], cert, error)) return false;
        intermediates.push_back(std::move(cert));
    }
    std::vector<X509Certificate> roots;
    for (const std::string& der : rootsDer) {
        X509Certificate root;
        if (!x509Parse(der, root, error)) return false;
        roots.push_back(std::move(root));
    }
    X509Certificate current;
    if (!x509Parse(chainDer[0], current, error)) return false;
    if (!x509CheckHostname(current, hostname)) {
        error = "X.509 hostname mismatch";
        return false;
    }
    if (!x509CheckValidity(current, unixTime)) {
        error = "X.509 certificate is not valid at current time";
        return false;
    }
    if (current.hasKeyUsage && (current.keyUsageBits & 1u) == 0) {
        error = "X.509 leaf certificate lacks digitalSignature usage";
        return false;
    }
    if (current.hasExtendedKeyUsage && !current.serverAuth && !current.clientAuth) {
        error = "X.509 leaf certificate lacks server/client authentication usage";
        return false;
    }
    std::vector<bool> used(intermediates.size(), false);
    for (int depth = 0; depth < 9; ++depth) {
        // Direct trust anchor match.
        for (const auto& root : roots) {
            if (root.der == current.der) {
                if (!root.isCA || !x509CheckValidity(root, unixTime) ||
                    !x509VerifySignature(root, root)) {
                    error = "X.509 trust anchor is invalid";
                    return false;
                }
                return true;
            }
            if (root.subjectDer == current.issuerDer) {
                if (root.isCA && x509VerifySignature(current, root)) {
                    if (!x509CheckValidity(root, unixTime) || !x509VerifySignature(root, root)) {
                        error = "X.509 trust anchor is invalid";
                        return false;
                    }
                    if (root.hasKeyUsage && (root.keyUsageBits & (1u << 5)) == 0) {
                        error = "X.509 trust anchor lacks keyCertSign";
                        return false;
                    }
                    if (root.pathLen >= 0 && depth > root.pathLen) {
                        error = "X.509 path length constraint exceeded";
                        return false;
                    }
                    return true;
                }
            }
        }
        for (size_t i = 0; i < intermediates.size(); ++i) {
            if (used[i]) continue;
            const X509Certificate& issuer = intermediates[i];
            if (issuer.subjectDer != current.issuerDer) continue;
            if (!issuer.isCA || !x509CheckValidity(issuer, unixTime) ||
                !x509VerifySignature(current, issuer)) continue;
            if (issuer.hasKeyUsage && (issuer.keyUsageBits & (1u << 5)) == 0) continue;
            if (issuer.pathLen >= 0 && depth > issuer.pathLen) continue;
            used[i] = true;
            current = issuer;
            goto next_level;
        }
        error = "X.509 certificate chain could not be built to a trusted root";
        return false;
    next_level:
        continue;
    }
    error = "X.509 chain exceeds maximum depth";
    return false;
}

bool parseP256PrivateKey(const std::string& keyDer, std::string& privateKey32) {
    if (keyDer.size() < 32 || keyDer.size() > 4096) return false;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(keyDer.data());
    DerReader top(data, keyDer.size());
    Slice outer;
    if (!top.readTlv(0x30, outer) || !top.done()) return false;
    auto parseEcPrivate = [&](const uint8_t* d, size_t s) -> bool {
        DerReader seq(d, s);
        Slice body;
        if (!seq.readTlv(0x30, body) || !seq.done()) return false;
        DerReader r(d, body.end, body.begin);
        Slice version;
        if (!r.readTlv(0x02, version) || version.size() != 1 || d[version.begin] != 1) return false;
        Slice key;
        if (!r.readTlv(0x04, key) || key.size() != 32) return false;
        privateKey32.assign(reinterpret_cast<const char*>(d + key.begin), 32);
        return true;
    };
    DerReader r(data, outer.end, outer.begin);
    Slice version;
    if (!r.readTlv(0x02, version) || version.size() != 1) return false;
    uint8_t versionValue = data[version.begin];
    uint8_t nextTag = 0;
    if (!r.peekTag(nextTag)) return false;
    if (versionValue == 1 && nextTag == 0x04) {
        Slice key;
        if (!r.readTlv(0x04, key) || key.size() != 32) return false;
        privateKey32.assign(reinterpret_cast<const char*>(data + key.begin), 32);
        return true;
    }
    if (versionValue == 0 && nextTag == 0x30) {
        std::string algOid;
        std::vector<uint8_t> params;
        size_t ignored = 0;
        if (!parseAlgorithm(r, algOid, params, ignored) || algOid != "1.2.840.10045.2.1") {
            return false;
        }
        Slice privateKeyOctets;
        if (!r.readTlv(0x04, privateKeyOctets) || privateKeyOctets.size() > 512) return false;
        return parseEcPrivate(data + privateKeyOctets.begin, privateKeyOctets.size());
    }
    return false;
}

} // namespace stdlib
} // namespace nevaarize
