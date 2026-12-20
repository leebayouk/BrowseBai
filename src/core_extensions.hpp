#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace browsebai {

bool IsValidPeHeader(const uint8_t* data, size_t size);
std::string ExtractPeFileVersionFromBytes(const uint8_t* data, size_t size);

std::string ComputeExtensionIdFromPublicKey(const uint8_t* key_data, size_t key_size);
std::string Base64EncodeBytes(const uint8_t* data, size_t size);
std::string ExtractCrxPublicKeyBase64(const uint8_t* crx_data, size_t crx_size, std::string_view expected_ext_id = {});
std::string InjectManifestKey(std::string_view manifest_json, std::string_view key_b64);
uint32_t ParseUpdatedFromPidArg(std::string_view arg);

bool IsSafeArchiveEntryPath(std::string_view entry_path);
bool ValidateZipArchiveBytes(const uint8_t* data, size_t size, std::string* bad_entry_out = nullptr);
bool ValidateZipFilePaths(const std::filesystem::path& zip_path, std::string* bad_entry_out = nullptr);

} // namespace browsebai
