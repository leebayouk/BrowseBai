#include "core_logic.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace browsebai {

namespace {
uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
} // namespace

std::string ExtractPeFileVersionFromBytes(const uint8_t* data, size_t size) {
    if (!IsValidPeHeader(data, size)) return {};
    auto rd16 = [&](size_t off) -> uint16_t {
        return static_cast<uint16_t>(data[off]) | (static_cast<uint16_t>(data[off + 1]) << 8);
    };
    auto rd32 = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(data[off]) |
               (static_cast<uint32_t>(data[off + 1]) << 8) |
               (static_cast<uint32_t>(data[off + 2]) << 16) |
               (static_cast<uint32_t>(data[off + 3]) << 24);
    };

    const uint32_t pe_off = rd32(0x3C);
    if (pe_off < 0x40 || static_cast<size_t>(pe_off) + 24u > size) return {};
    if (data[pe_off] != 'P' || data[pe_off + 1] != 'E' || data[pe_off + 2] != 0 || data[pe_off + 3] != 0) {
        return {};
    }
    const uint16_t num_sections = rd16(pe_off + 6);
    const uint16_t opt_hdr_size = rd16(pe_off + 20);
    const size_t sec_table = static_cast<size_t>(pe_off) + 24u + static_cast<size_t>(opt_hdr_size);

    auto scan_range = [&](size_t start, size_t end) -> std::string {
        if (end > size || start + 52u > end) return {};
        for (size_t i = start; i + 52u <= end; i += 2) {
            if (data[i] == 0xBD && data[i + 1] == 0x04 && data[i + 2] == 0xEF && data[i + 3] == 0xFE) {
                const uint32_t struc_ver = rd32(i + 4);
                const uint32_t file_ms = rd32(i + 8);
                const uint32_t file_ls = rd32(i + 12);
                const uint32_t file_os = rd32(i + 32);
                if (struc_ver == 0x00010000u && (file_os == 0x00040004u || file_os == 0x00000004u || file_os == 0x00040000u)) {
                    const uint32_t maj = (file_ms >> 16) & 0xFFFFu;
                    const uint32_t min = file_ms & 0xFFFFu;
                    const uint32_t pat = (file_ls >> 16) & 0xFFFFu;
                    return std::to_string(maj) + "." + std::to_string(min) + "." + std::to_string(pat);
                }
            }
        }
        return {};
    };

    if (sec_table + static_cast<size_t>(num_sections) * 40u <= size) {
        for (uint16_t s = 0; s < num_sections; ++s) {
            const size_t sh = sec_table + static_cast<size_t>(s) * 40u;
            if (data[sh] == '.' && data[sh + 1] == 'r' && data[sh + 2] == 's' &&
                data[sh + 3] == 'r' && data[sh + 4] == 'c') {
                const size_t raw_size = rd32(sh + 16);
                const size_t raw_ptr = rd32(sh + 20);
                if (raw_ptr < size && raw_size >= 52u) {
                    const size_t end = std::min<size_t>(size, raw_ptr + raw_size);
                    std::string v = scan_range(raw_ptr, end);
                    if (!v.empty()) return v;
                }
            }
        }
    }
    return {};
}

 // namespace


namespace {

std::array<uint8_t, 32> Sha256Bytes(const uint8_t* data, size_t len) {
    static constexpr uint32_t kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    auto rotr = [](uint32_t x, uint32_t n) -> uint32_t { return (x >> n) | (x << (32u - n)); };

    const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    const size_t pad_len = ((len + 9 + 63) / 64) * 64;
    std::vector<uint8_t> msg(pad_len, 0);
    if (len > 0 && data) std::copy(data, data + len, msg.begin());
    msg[len] = 0x80u;
    for (int i = 0; i < 8; ++i) {
        msg[pad_len - 1 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    }

    for (size_t off = 0; off < pad_len; off += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[off + i * 4]) << 24) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(msg[off + i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
    }
    return out;
}

bool ReadProtoVarint(const uint8_t* buf, size_t size, size_t& pos, uint64_t& val_out) {
    val_out = 0;
    int shift = 0;
    while (pos < size && shift < 64) {
        const uint8_t b = buf[pos++];
        val_out |= static_cast<uint64_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) return true;
        shift += 7;
    }
    return false;
}

bool SkipProtoField(const uint8_t* buf, size_t size, size_t& pos, uint64_t wire_type) {
    if (wire_type == 0) {
        uint64_t dummy = 0;
        return ReadProtoVarint(buf, size, pos, dummy);
    }
    if (wire_type == 1) {
        if (pos + 8 > size) return false;
        pos += 8;
        return true;
    }
    if (wire_type == 2) {
        uint64_t len = 0;
        if (!ReadProtoVarint(buf, size, pos, len) || pos + len > size) return false;
        pos += static_cast<size_t>(len);
        return true;
    }
    if (wire_type == 5) {
        if (pos + 4 > size) return false;
        pos += 4;
        return true;
    }
    return false;
}

std::string BytesToCrxExtId(const uint8_t* raw16) {
    std::string id;
    id.reserve(32);
    for (int i = 0; i < 16; ++i) {
        id.push_back(static_cast<char>('a' + ((raw16[i] >> 4) & 0x0Fu)));
        id.push_back(static_cast<char>('a' + (raw16[i] & 0x0Fu)));
    }
    return id;
}

} // namespace

std::string ComputeExtensionIdFromPublicKey(const uint8_t* key_data, size_t key_size) {
    if (!key_data || key_size == 0) return {};
    const auto digest = Sha256Bytes(key_data, key_size);
    return BytesToCrxExtId(digest.data());
}

std::string Base64EncodeBytes(const uint8_t* data, size_t size) {
    if (!data || size == 0) return {};
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < size) ? data[i + 1] : 0;
        const uint32_t b2 = (i + 2 < size) ? data[i + 2] : 0;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTab[(triple >> 18) & 0x3Fu]);
        out.push_back(kTab[(triple >> 12) & 0x3Fu]);
        out.push_back((i + 1 < size) ? kTab[(triple >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2 < size) ? kTab[triple & 0x3Fu] : '=');
    }
    return out;
}

std::string ExtractCrxPublicKeyBase64(const uint8_t* crx_data, size_t crx_size, std::string_view expected_ext_id) {
    if (!crx_data || crx_size < 16) return {};
    if (crx_data[0] != 'C' || crx_data[1] != 'r' || crx_data[2] != '2' || crx_data[3] != '4') return {};

    const uint32_t ver = ReadLe32(crx_data + 4);
    if (ver == 2) {
        const uint32_t pk_len = ReadLe32(crx_data + 8);
        if (pk_len == 0 || 16ULL + pk_len > crx_size) return {};
        return Base64EncodeBytes(crx_data + 16, pk_len);
    }
    if (ver != 3) return {};

    const uint32_t hdr_len = ReadLe32(crx_data + 8);
    if (hdr_len == 0 || 12ULL + hdr_len > crx_size) return {};

    const uint8_t* hdr = crx_data + 12;
    std::string target_id = ToLowerAscii(Trim(expected_ext_id));
    std::vector<std::pair<const uint8_t*, size_t>> candidate_keys;

    size_t pos = 0;
    while (pos < hdr_len) {
        uint64_t tag = 0;
        if (!ReadProtoVarint(hdr, hdr_len, pos, tag)) break;
        const uint64_t field = tag >> 3;
        const uint64_t wire = tag & 0x7u;

        if ((field == 2 || field == 3) && wire == 2) {
            uint64_t proof_len = 0;
            if (!ReadProtoVarint(hdr, hdr_len, pos, proof_len) || pos + proof_len > hdr_len) break;
            const uint8_t* proof = hdr + pos;
            pos += static_cast<size_t>(proof_len);

            // AsymmetricKeyProof: field 1 = public_key (bytes)
            size_t ppos = 0;
            while (ppos < proof_len) {
                uint64_t ptag = 0;
                if (!ReadProtoVarint(proof, static_cast<size_t>(proof_len), ppos, ptag)) break;
                const uint64_t pfield = ptag >> 3;
                const uint64_t pwire = ptag & 0x7u;
                if (pfield == 1 && pwire == 2) {
                    uint64_t klen = 0;
                    if (!ReadProtoVarint(proof, static_cast<size_t>(proof_len), ppos, klen) || ppos + klen > proof_len) break;
                    if (klen > 0) candidate_keys.push_back({proof + ppos, static_cast<size_t>(klen)});
                    ppos += static_cast<size_t>(klen);
                } else {
                    if (!SkipProtoField(proof, static_cast<size_t>(proof_len), ppos, pwire)) break;
                }
            }
        } else if (field == 10000 && wire == 2) {
            uint64_t sd_len = 0;
            if (!ReadProtoVarint(hdr, hdr_len, pos, sd_len) || pos + sd_len > hdr_len) break;
            const uint8_t* sd = hdr + pos;
            pos += static_cast<size_t>(sd_len);
            if (target_id.empty()) {
                size_t spos = 0;
                while (spos < sd_len) {
                    uint64_t stag = 0;
                    if (!ReadProtoVarint(sd, static_cast<size_t>(sd_len), spos, stag)) break;
                    const uint64_t sfield = stag >> 3;
                    const uint64_t swire = stag & 0x7u;
                    if (sfield == 1 && swire == 2) {
                        uint64_t cid_len = 0;
                        if (!ReadProtoVarint(sd, static_cast<size_t>(sd_len), spos, cid_len) || spos + cid_len > sd_len) break;
                        if (cid_len == 16) target_id = BytesToCrxExtId(sd + spos);
                        spos += static_cast<size_t>(cid_len);
                    } else {
                        if (!SkipProtoField(sd, static_cast<size_t>(sd_len), spos, swire)) break;
                    }
                }
            }
        } else {
            if (!SkipProtoField(hdr, hdr_len, pos, wire)) break;
        }
    }

    if (candidate_keys.empty()) return {};
    if (!target_id.empty()) {
        for (const auto& [kptr, klen] : candidate_keys) {
            if (ComputeExtensionIdFromPublicKey(kptr, klen) == target_id) {
                return Base64EncodeBytes(kptr, klen);
            }
        }
    }
    return Base64EncodeBytes(candidate_keys.front().first, candidate_keys.front().second);
}

std::string InjectManifestKey(std::string_view manifest_json, std::string_view key_b64) {
    std::string out(manifest_json);
    if (key_b64.empty() || out.empty()) return out;

    // Preserve existing "key" if already present
    if (ManifestHasPublicKey(manifest_json)) {
        return out;
    }

    size_t start = 0;
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF) {
        start = 3;
    }
    const size_t brace = out.find('{', start);
    if (brace == std::string::npos) return out;

    const std::string insertion = "\n  \"key\": \"" + std::string(key_b64) + "\",";
    out.insert(brace + 1, insertion);
    return out;
}


uint32_t ParseUpdatedFromPidArg(std::string_view arg) {
    static constexpr std::string_view kPrefix = "--updated-from-pid=";
    if (!arg.starts_with(kPrefix)) return 0;
    const std::string_view num = arg.substr(kPrefix.size());
    if (num.empty() || num.size() > 10) return 0;
    uint64_t val = 0;
    for (char c : num) {
        if (c < '0' || c > '9') return 0;
        val = val * 10 + static_cast<uint64_t>(c - '0');
    }
    return (val > 0 && val <= 0xFFFFFFFFULL) ? static_cast<uint32_t>(val) : 0;
}

bool IsValidPeHeader(const uint8_t* data, size_t size) {
    return data && size >= 64 && data[0] == 'M' && data[1] == 'Z';
}



namespace {

uint16_t ReadZipLe16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadZipLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

struct ZipEocdInfo {
    uint32_t total_entries = 0;
    uint32_t cd_size = 0;
    uint32_t cd_offset = 0;
    uint64_t eocd_file_offset = 0;
};

bool FindZipEocdInTail(const uint8_t* tail, size_t tail_size, uint64_t tail_file_offset, ZipEocdInfo& out) {
    if (!tail || tail_size < 22) return false;
    for (size_t i = tail_size - 22; ; --i) {
        if (ReadZipLe32(tail + i) == 0x06054b50u) {
            const uint16_t comment_len = ReadZipLe16(tail + i + 20);
            if (i + 22u + comment_len == tail_size) {
                const uint16_t disk_num = ReadZipLe16(tail + i + 4);
                const uint16_t cd_disk = ReadZipLe16(tail + i + 6);
                const uint16_t disk_entries = ReadZipLe16(tail + i + 8);
                const uint16_t total_entries = ReadZipLe16(tail + i + 10);
                const uint32_t cd_size = ReadZipLe32(tail + i + 12);
                const uint32_t cd_offset = ReadZipLe32(tail + i + 16);
                if (disk_num != 0 || cd_disk != 0 || disk_entries != total_entries) return false;
                if (total_entries == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) return false;
                out.total_entries = total_entries;
                out.cd_size = cd_size;
                out.cd_offset = cd_offset;
                out.eocd_file_offset = tail_file_offset + static_cast<uint64_t>(i);
                return true;
            }
        }
        if (i == 0) break;
    }
    return false;
}

} // namespace

bool IsSafeArchiveEntryPath(std::string_view entry_path) {
    if (entry_path.empty()) return false;
    if (entry_path.front() == '/' || entry_path.front() == '\\') return false;
    for (char c : entry_path) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20u || c == ':') return false;
    }
    size_t pos = 0;
    while (pos < entry_path.size()) {
        size_t sep = entry_path.find_first_of("/\\", pos);
        const std::string_view seg = (sep == std::string_view::npos)
                                         ? entry_path.substr(pos)
                                         : entry_path.substr(pos, sep - pos);
        if (seg == "..") return false;
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return true;
}

bool ValidateZipCentralDirectory(const uint8_t* cd_data, size_t cd_size,
                                 uint32_t expected_entries, std::string* bad_entry_out) {
    if (expected_entries == 0) return cd_size == 0;
    if (!cd_data || cd_size < 46) return false;

    size_t pos = 0;
    for (uint32_t idx = 0; idx < expected_entries; ++idx) {
        if (pos + 46 > cd_size) return false;
        if (ReadZipLe32(cd_data + pos) != 0x02014b50u) return false;

        const uint16_t version_made_by = ReadZipLe16(cd_data + pos + 4);
        const uint16_t name_len = ReadZipLe16(cd_data + pos + 28);
        const uint16_t extra_len = ReadZipLe16(cd_data + pos + 30);
        const uint16_t comment_len = ReadZipLe16(cd_data + pos + 32);
        const uint32_t external_attr = ReadZipLe32(cd_data + pos + 38);

        const size_t var_len = static_cast<size_t>(name_len) + extra_len + comment_len;
        if (var_len > cd_size - (pos + 46)) return false;

        const std::string_view name(reinterpret_cast<const char*>(cd_data + pos + 46), name_len);
        const uint8_t host_os = static_cast<uint8_t>(version_made_by >> 8);
        const bool is_unix_symlink = (host_os == 3u) && (((external_attr >> 16) & 0xF000u) == 0xA000u);

        if (is_unix_symlink || !IsSafeArchiveEntryPath(name)) {
            if (bad_entry_out) *bad_entry_out = std::string(name);
            return false;
        }
        pos += 46 + var_len;
    }
    return true;
}

bool ValidateZipArchiveBytes(const uint8_t* data, size_t size, std::string* bad_entry_out) {
    if (!data || size < 22) return false;
    const size_t tail_len = std::min<size_t>(size, 65557u);
    const size_t tail_off = size - tail_len;
    ZipEocdInfo eocd{};
    if (!FindZipEocdInTail(data + tail_off, tail_len, static_cast<uint64_t>(tail_off), eocd)) {
        return false;
    }
    constexpr uint32_t kMaxCdBytes = 16u * 1024u * 1024u;
    if (eocd.cd_size > kMaxCdBytes) return false;
    if (static_cast<uint64_t>(eocd.cd_offset) > eocd.eocd_file_offset) return false;
    if (static_cast<uint64_t>(eocd.cd_size) > eocd.eocd_file_offset - static_cast<uint64_t>(eocd.cd_offset)) return false;
    return ValidateZipCentralDirectory(data + eocd.cd_offset, eocd.cd_size, eocd.total_entries, bad_entry_out);
}

bool ValidateZipFilePaths(const std::filesystem::path& zip_path, std::string* bad_entry_out) {
    std::error_code ec;
    const uintmax_t fsize = std::filesystem::file_size(zip_path, ec);
    if (ec || fsize < 22) return false;

    std::ifstream in(zip_path, std::ios::binary);
    if (!in.is_open()) return false;

    const size_t tail_len = static_cast<size_t>(std::min<uintmax_t>(fsize, 65557u));
    const uint64_t tail_off = static_cast<uint64_t>(fsize) - static_cast<uint64_t>(tail_len);
    std::vector<uint8_t> tail(tail_len);
    in.seekg(static_cast<std::streamoff>(tail_off), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail_len))) {
        return false;
    }

    ZipEocdInfo eocd{};
    if (!FindZipEocdInTail(tail.data(), tail.size(), tail_off, eocd)) {
        return false;
    }
    constexpr uint32_t kMaxCdBytes = 16u * 1024u * 1024u;
    if (eocd.cd_size > kMaxCdBytes) return false;
    if (static_cast<uint64_t>(eocd.cd_offset) > eocd.eocd_file_offset) return false;
    if (static_cast<uint64_t>(eocd.cd_size) > eocd.eocd_file_offset - static_cast<uint64_t>(eocd.cd_offset)) return false;

    if (eocd.cd_size == 0) {
        return eocd.total_entries == 0;
    }
    std::vector<uint8_t> cd(eocd.cd_size);
    in.seekg(static_cast<std::streamoff>(eocd.cd_offset), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(eocd.cd_size))) {
        return false;
    }
    return ValidateZipCentralDirectory(cd.data(), cd.size(), eocd.total_entries, bad_entry_out);
}



} // namespace browsebai
