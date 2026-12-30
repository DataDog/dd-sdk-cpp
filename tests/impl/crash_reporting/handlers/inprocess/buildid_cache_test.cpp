// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "datadog/impl/crash_reporting/handlers/inprocess/buildid_cache.hpp"

#include <elf.h>

#include <catch2/catch_template_test_macros.hpp>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

#include "support/catch.hpp"
#include "support/tempdir.hpp"

using namespace datadog::impl;

// A minimal ELF file containing one metadata segment and its GNU Build ID note:
//   [file header][segment header][note header: 12B][GNU\0: 4B][ID + padding]
// For ELF64 with a 3-byte ID: offsets 0, 64, 120, 132, 136; total size 140 bytes.
template <typename FileHeader>
static std::string make_elf_image_with_build_id(std::string_view build_id) {
  // Match the segment layout to the file's 32-bit or 64-bit header layout.
  constexpr bool IS_64BIT = std::is_same_v<FileHeader, Elf64_Ehdr>;
  using SegmentHeader = std::conditional_t<IS_64BIT, Elf64_Phdr, Elf32_Phdr>;

  FileHeader file_header{};
  std::memcpy(file_header.e_ident, ELFMAG, SELFMAG);  // ELF file signature.
  file_header.e_ident[EI_CLASS] = IS_64BIT ? ELFCLASS64 : ELFCLASS32;
  file_header.e_ident[EI_DATA] = ELFDATA2LSB;  // Least significant byte first.
  file_header.e_ident[EI_VERSION] = EV_CURRENT;
  file_header.e_type = ET_DYN;  // Shared library.
  file_header.e_version = EV_CURRENT;
  file_header.e_ehsize = sizeof(FileHeader);
  file_header.e_phoff = sizeof(FileHeader);  // Segment table follows the file header.
  file_header.e_phentsize = sizeof(SegmentHeader);
  file_header.e_phnum = 1;

  // Both ELF formats use the same 12-byte note header.
  Elf32_Nhdr note_header{};
  note_header.n_namesz = 4;  // "GNU" plus its terminating zero.
  note_header.n_descsz = static_cast<uint32_t>(build_id.size());
  note_header.n_type = NT_GNU_BUILD_ID;

  SegmentHeader segment{};
  segment.p_type = PT_NOTE;  // Metadata, rather than executable code.
  segment.p_offset = sizeof(FileHeader) + sizeof(SegmentHeader);
  const size_t PADDED_ID_BYTES = ((build_id.size() + 3) / 4) * 4;
  segment.p_filesz = sizeof(note_header) + 4 + PADDED_ID_BYTES;

  std::string image;
  image.append(reinterpret_cast<const char*>(&file_header), sizeof(file_header));
  image.append(reinterpret_cast<const char*>(&segment), sizeof(segment));
  image.append(reinterpret_cast<const char*>(&note_header), sizeof(note_header));
  image.append("GNU", 4);
  image.append(build_id);
  // ELF note fields occupy multiples of four bytes: a 3-byte ID needs one pad byte.
  image.append(PADDED_ID_BYTES - build_id.size(), '\0');
  return image;
}

TEMPLATE_TEST_CASE(
    "ReadElfBuildId returns the exact lowercase hex ID",
    "[unit][crash_reporting]",
    Elf32_Ehdr,
    Elf64_Ehdr
) {
  // Include zero and high-bit bytes to catch signed-char and formatting mistakes.
  const std::string BUILD_ID("\x00\x01\x7f\x80\xab\xff", 6);

  TempDirectory tmpdir;
  tmpdir.WriteFile("image", make_elf_image_with_build_id<TestType>(BUILD_ID));
  const std::string PATH = tmpdir.path + "/image";
  char output[MAX_BUILD_ID_LENGTH] = {};

  REQUIRE(ReadElfBuildId(PATH.c_str(), output, sizeof(output)));
  CHECK(std::string(output) == "00017f80abff");
}

TEMPLATE_TEST_CASE(
    "ReadElfBuildId handles missing or unusable Build IDs",
    "[unit][crash_reporting]",
    Elf32_Ehdr,
    Elf64_Ehdr
) {
  TempDirectory tmpdir;
  const std::string PATH = tmpdir.path + "/image";
  auto image = make_elf_image_with_build_id<TestType>("test");
  char output[MAX_BUILD_ID_LENGTH] = {};

  SECTION("The file is missing") { image.clear(); }

  SECTION("The file header is truncated") { image.resize(4); }

  SECTION("The note is truncated") { image.pop_back(); }

  SECTION("The Build ID is empty") {
    image = make_elf_image_with_build_id<TestType>("");
  }

  SECTION("The Build ID is too long") {
    image = make_elf_image_with_build_id<TestType>(std::string(32, 'x'));
  }

  SECTION("The note claims more bytes than the file contains") {
    using SegmentHeader = std::
        conditional_t<std::is_same_v<TestType, Elf64_Ehdr>, Elf64_Phdr, Elf32_Phdr>;
    const size_t NOTE_OFFSET = sizeof(TestType) + sizeof(SegmentHeader);
    Elf32_Nhdr note_header{};
    std::memcpy(&note_header, image.data() + NOTE_OFFSET, sizeof(note_header));
    // Exercise overflow-safe length checks before the reader accesses the ID bytes.
    note_header.n_descsz = std::numeric_limits<uint32_t>::max();
    std::memcpy(image.data() + NOTE_OFFSET, &note_header, sizeof(note_header));
  }

  if (!image.empty()) {
    tmpdir.WriteFile("image", image);
  }
  CHECK_FALSE(ReadElfBuildId(PATH.c_str(), output, sizeof(output)));
}
