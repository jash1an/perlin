#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::mods {
    struct Semver {
        std::array<unsigned, 3> core{};
        std::string prerelease;

        friend bool operator==(const Semver& a, const Semver& b) = default;
    };

    struct UpdateSource {
        std::string url;
        std::string asset;

        bool empty() const { return url.empty(); }
    };

    inline std::string ToLowerAscii(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
        return out;
    }

    inline std::optional<Semver> ParseSemver(std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
        if (text.empty()) return std::nullopt;
        if (text.front() == 'v' || text.front() == 'V') text.remove_prefix(1);
        if (text.empty()) return std::nullopt;

        // Strip build metadata (+...)
        if (auto plus = text.find('+'); plus != std::string_view::npos) text = text.substr(0, plus);

        Semver out;
        if (auto dash = text.find('-'); dash != std::string_view::npos) {
            out.prerelease = std::string(text.substr(dash + 1));
            text = text.substr(0, dash);
            if (out.prerelease.empty()) return std::nullopt;
        }
        if (text.empty()) return std::nullopt;

        for (size_t i = 0; i < 3; ++i) {
            if (text.empty()) {
                if (i == 0) return std::nullopt;
                break;
            }
            const auto* end = text.data() + text.size();
            unsigned val = 0;
            const auto [p, ec] = std::from_chars(text.data(), end, val);
            if (ec != std::errc{} || p == text.data()) return std::nullopt;
            out.core[i] = val;
            if (p == end) break;
            if (*p != '.') return std::nullopt;
            if (i == 2) return std::nullopt;
            text.remove_prefix(static_cast<size_t>(p - text.data()) + 1);
            if (text.empty()) return std::nullopt;
        }
        return out;
    }

    // Returns < 0 if a < b, 0 if equal, > 0 if a > b.
    // Follows SemVer 2.0.0 precedence: core numbers first, then prerelease < release.
    inline int CompareSemver(const Semver& a, const Semver& b) {
        for (size_t i = 0; i < 3; ++i) {
            if (a.core[i] < b.core[i]) return -1;
            if (a.core[i] > b.core[i]) return 1;
        }
        if (a.prerelease == b.prerelease) return 0;
        if (a.prerelease.empty()) return 1;
        if (b.prerelease.empty()) return -1;

        std::string_view pa = a.prerelease;
        std::string_view pb = b.prerelease;
        while (!pa.empty() && !pb.empty()) {
            const auto da = pa.find('.');
            const auto db = pb.find('.');
            const auto ia = pa.substr(0, da);
            const auto ib = pb.substr(0, db);
            if (ia != ib) {
                const auto parseNum = [](std::string_view s) -> std::optional<unsigned long long> {
                    if (s.empty()) return std::nullopt;
                    unsigned long long v = 0;
                    const auto* end = s.data() + s.size();
                    const auto [p, ec] = std::from_chars(s.data(), end, v);
                    if (ec == std::errc{} && p == end) return v;
                    return std::nullopt;
                };
                const auto na = parseNum(ia);
                const auto nb = parseNum(ib);
                if (na && nb) return *na < *nb ? -1 : 1;
                if (na) return -1;
                if (nb) return 1;
                return ia < ib ? -1 : 1;
            }
            pa = da == std::string_view::npos ? std::string_view{} : pa.substr(da + 1);
            pb = db == std::string_view::npos ? std::string_view{} : pb.substr(db + 1);
        }
        if (pa.empty() && pb.empty()) return 0;
        return pa.empty() ? -1 : 1;
    }

    inline bool IsNewerVersion(std::string_view candidate, std::string_view current) {
        const auto c = ParseSemver(candidate);
        const auto cur = ParseSemver(current);
        if (!c || !cur) return false;
        return CompareSemver(*c, *cur) > 0;
    }

    inline bool IsPrivateOrLoopbackHost(std::string_view host) {
        const std::string lower = ToLowerAscii(host);
        if (lower.empty() || lower == "localhost" || lower.ends_with(".localhost")) return true;
        if (lower == "::1" || lower == "[::1]" || lower == "0.0.0.0") return true;

        std::array<unsigned, 4> ip{};
        std::string_view rest = lower;
        bool isIpv4 = true;
        for (size_t i = 0; i < 4; ++i) {
            const auto* end = rest.data() + rest.size();
            unsigned v = 0;
            const auto [p, ec] = std::from_chars(rest.data(), end, v);
            if (ec != std::errc{} || p == rest.data() || v > 255) {
                isIpv4 = false;
                break;
            }
            ip[i] = v;
            if (i < 3) {
                if (p == end || *p != '.') {
                    isIpv4 = false;
                    break;
                }
                rest.remove_prefix(static_cast<size_t>(p - rest.data()) + 1);
            } else if (p != end) {
                isIpv4 = false;
            }
        }
        if (isIpv4) {
            if (ip[0] == 127 || ip[0] == 10 || ip[0] == 0) return true;
            if (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) return true;
            if (ip[0] == 192 && ip[1] == 168) return true;
            if (ip[0] == 169 && ip[1] == 254) return true;
        }
        return false;
    }

    // Validates that an update URL is a safe HTTPS URL (no control chars, whitespace,
    // userinfo, or loopback/private IP hosts).
    inline bool ValidateUpdateUrl(std::string_view url) {
        constexpr std::string_view kScheme = "https://";
        if (url.size() <= kScheme.size()) return false;
        if (ToLowerAscii(url.substr(0, kScheme.size())) != kScheme) return false;
        for (unsigned char c : url) {
            if (c <= 0x20 || c == 0x7f) return false;
        }
        const std::string_view afterScheme = url.substr(kScheme.size());
        const auto pathPos = afterScheme.find_first_of("/?#");
        const std::string_view authority = afterScheme.substr(0, pathPos);
        if (authority.empty() || authority.find('@') != std::string_view::npos) return false;

        std::string_view host = authority;
        if (host.front() == '[') {
            const auto close = host.find(']');
            if (close == std::string_view::npos) return false;
            host = host.substr(0, close + 1);
        } else if (const auto colon = host.rfind(':'); colon != std::string_view::npos) {
            const std::string_view port = host.substr(colon + 1);
            if (port.empty()) return false;
            for (unsigned char c : port) {
                if (!std::isdigit(c)) return false;
            }
            host = host.substr(0, colon);
        }
        if (host.empty() || (host.find('.') == std::string_view::npos && host.front() != '[')) return false;
        return !IsPrivateOrLoopbackHost(host);
    }

    inline bool IsGitHubReleasesUrl(std::string_view url) {
        if (!ValidateUpdateUrl(url)) return false;
        const std::string lower = ToLowerAscii(url);
        constexpr std::string_view kPrefix = "https://api.github.com/repos/";
        if (!lower.starts_with(kPrefix)) return false;
        std::string_view rest = std::string_view(lower).substr(kPrefix.size());
        if (const auto q = rest.find_first_of("?#"); q != std::string_view::npos) rest = rest.substr(0, q);
        if (rest.ends_with("/")) rest.remove_suffix(1);
        return rest.ends_with("/releases/latest") || rest.ends_with("/releases");
    }

    // Matches a release asset filename against the configured asset name or mod id.
    inline bool MatchReleaseAsset(std::string_view assetName, std::string_view modId,
                                  std::string_view configuredAsset = {}) {
        const std::string name = ToLowerAscii(assetName);
        if (name.empty()) return false;
        if (!configuredAsset.empty()) return name == ToLowerAscii(configuredAsset);

        const std::string id = ToLowerAscii(modId);
        if (id.empty() || !name.ends_with(".perlinmod")) return false;
        const std::string exact = id + ".perlinmod";
        if (name == exact) return true;
        if (name.starts_with(id + "-") || name.starts_with(id + "_")) return true;
        return false;
    }

    // Extracts a lowercase 64-character hex SHA-256 digest from "sha256:<hex>" or raw "<hex>".
    inline std::optional<std::string> ParseSha256Digest(std::string_view digest) {
        if (digest.starts_with("sha256:") || digest.starts_with("SHA256:")) digest.remove_prefix(7);
        if (digest.size() != 64) return std::nullopt;
        std::string out;
        out.reserve(64);
        for (unsigned char c : digest) {
            if (!std::isxdigit(c)) return std::nullopt;
            out.push_back(static_cast<char>(std::tolower(c)));
        }
        return out;
    }
}
