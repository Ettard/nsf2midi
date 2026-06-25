#include "nsf.h"
#include <cstdio>
#include <cstring>

static void print_usage(const char* prog) {
    printf("NSF Parser — NES Sound Format Analyzer\n");
    printf("Usage: %s [options] <file.nsf>\n\n", prog);
    printf("Options:\n");
    printf("  -h, --help          Show this help\n");
    printf("  -a, --apu           Show APU register access analysis\n");
    printf("  -v, --verbose       Show all details\n");
    printf("  --hex-dump <addr>   Hex dump ROM data at given CPU address\n");
    printf("  --json              Output in JSON format (machine-readable)\n");
    printf("\n");
    printf("Examples:\n");
    printf("  %s song.nsf                  Print file info\n", prog);
    printf("  %s -a song.nsf               Print file info + APU analysis\n", prog);
    printf("  %s --hex-dump 0x8000 song.nsf  Dump ROM at address $8000\n", prog);
}

static void hex_dump(const uint8_t* data, int offset, int size, int bytes_per_row) {
    for (int i = 0; i < size; i += bytes_per_row) {
        printf("  $%04X |", offset + i);
        for (int j = 0; j < bytes_per_row && (i + j) < size; j++) {
            printf(" %02X", data[i + j]);
        }
        printf("\n");
    }
}

static void print_json(const NsfFile& nsf) {
    const NsfHeader& h = nsf.header;

    auto json_str = [](const char* buf, int len) -> std::string {
        std::string s;
        for (int i = 0; i < len && buf[i]; i++) {
            char c = buf[i];
            if (c == '"') s += "\\\"";
            else if (c == '\\') s += "\\\\";
            else if (c >= 0x20) s += c;
        }
        return s;
    };

    printf("{\n");
    printf("  \"file_size\": %zu,\n", nsf.file_size);
    printf("  \"header\": {\n");
    printf("    \"version\": %u,\n", h.version);
    printf("    \"total_songs\": %u,\n", h.total_songs);
    printf("    \"starting_song\": %u,\n", h.starting_song);
    printf("    \"load_addr\": \"$%04X\",\n", h.load_addr);
    printf("    \"init_addr\": \"$%04X\",\n", h.init_addr);
    printf("    \"play_addr\": \"$%04X\",\n", h.play_addr);
    printf("    \"song_name\": \"%s\",\n", json_str(h.song_name, 32).c_str());
    printf("    \"artist\": \"%s\",\n", json_str(h.artist, 32).c_str());
    printf("    \"copyright\": \"%s\",\n", json_str(h.copyright, 32).c_str());
    printf("    \"ntsc_speed_us\": %u,\n", h.ntsc_speed);
    printf("    \"ntsc_speed_hz\": %.2f,\n", 1000000.0 / h.ntsc_speed);
    printf("    \"pal_speed_us\": %u,\n", h.pal_speed);
    printf("    \"extra_chip\": \"%s\"\n", extra_chip_name(h.extra_chip).c_str());
    printf("  },\n");
    printf("  \"rom\": {\n");
    printf("    \"load_addr\": \"$%04X\",\n", h.load_addr);
    printf("    \"size_bytes\": %u,\n", nsf.rom_size);
    printf("    \"end_addr\": \"$%04X\"\n", nsf.rom_end);
    printf("  },\n");
    printf("  \"apu\": {\n");
    printf("    \"total_accesses\": %d,\n", nsf.apu_info.total_apu_accesses);
    printf("    \"pulse1\": %s,\n", nsf.apu_info.pulse1_used ? "true" : "false");
    printf("    \"pulse2\": %s,\n", nsf.apu_info.pulse2_used ? "true" : "false");
    printf("    \"triangle\": %s,\n", nsf.apu_info.triangle_used ? "true" : "false");
    printf("    \"noise\": %s,\n", nsf.apu_info.noise_used ? "true" : "false");
    printf("    \"dmc\": %s,\n", nsf.apu_info.dmc_used ? "true" : "false");
    printf("    \"status\": %s,\n", nsf.apu_info.status_used ? "true" : "false");
    printf("    \"frame_counter\": %s\n", nsf.apu_info.frame_counter_used ? "true" : "false");
    printf("  }\n");
    printf("}\n");
}

int main(int argc, char** argv) {
    const char* filepath = nullptr;
    bool show_apu = false;
    bool verbose = false;
    bool json_out = false;
    uint32_t hex_dump_addr = 0xFFFFFFFF; // none
    int hex_dump_size = 64;

    // Parse arguments
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--apu") == 0) {
            show_apu = true;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
            show_apu = true;
        } else if (strcmp(argv[i], "--json") == 0) {
            json_out = true;
            show_apu = true;
        } else if (strcmp(argv[i], "--hex-dump") == 0 && i + 1 < argc) {
            hex_dump_addr = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (argv[i][0] != '-') {
            filepath = argv[i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!filepath) {
        fprintf(stderr, "Error: No NSF file specified\n\n");
        print_usage(argv[0]);
        return 1;
    }

    // Load NSF file
    NsfFile nsf;
    if (!nsf_load(filepath, nsf)) {
        return 1;
    }

    // Run APU detection
    nsf_detect_apu_access(nsf);

    // Output
    if (json_out) {
        print_json(nsf);
    } else {
        nsf_print_info(nsf);

        if (show_apu) {
            nsf_print_apu_summary(nsf);
        }

        // Hex dump if requested
        if (hex_dump_addr != 0xFFFFFFFF) {
            int offset = addr_to_offset((uint16_t)hex_dump_addr, nsf.header.load_addr);
            if (offset >= 0 && offset < (int)nsf.rom_size) {
                int dump_size = hex_dump_size;
                if (offset + dump_size > (int)nsf.rom_size)
                    dump_size = (int)nsf.rom_size - offset;

                printf("\n╔════════════════════════════════════════════════════╗\n");
                printf("║  Hex Dump at CPU Address $%04X                     ║\n",
                       hex_dump_addr);
                printf("╚════════════════════════════════════════════════════╝\n\n");
                hex_dump(nsf.rom_data.data(), (int)hex_dump_addr, dump_size, 16);
            } else {
                fprintf(stderr, "Error: Address $%04X is not in ROM range ($%04X–$%04X)\n",
                        hex_dump_addr, nsf.header.load_addr, nsf.rom_end - 1);
            }
        }

        // Verbose: dump first bytes of ROM data
        if (verbose) {
            printf("\n╔════════════════════════════════════════════════════╗\n");
            printf("║  ROM Data Preview (first 256 bytes)                ║\n");
            printf("╚════════════════════════════════════════════════════╝\n\n");
            int preview_size = nsf.rom_size < 256 ? (int)nsf.rom_size : 256;
            hex_dump(nsf.rom_data.data(), nsf.header.load_addr, preview_size, 16);
        }
    }

    return 0;
}
