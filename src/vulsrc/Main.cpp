#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <defhelper.hpp>
#include <run.hpp>

#include "core/header.hpp"

TOP("./core/Core.hpp");
PROJECT("./core");

GLOBAL() {
    std::array<uint32_t, 4096> isa_instruction_memory{};
    std::array<uint8_t, 65536> isa_data_memory{};
}

SERVICE(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst) {
    uint64_t index = addr >> 2;
    if ((addr & 3ULL) != 0ULL || index >= isa_instruction_memory.size()) {
        std::printf("[FAIL] invalid instruction fetch address 0x%016llx\n",
                    static_cast<unsigned long long>(addr));
        std::exit(1);
    }
    inst = isa_instruction_memory[static_cast<size_t>(index)];
}

SERVICE(dmem,
    handshake=1,
    ready=true,
    ARG(uint64_t) addr,
    ARG(bool) write,
    ARG(uint64_t) wdata,
    ARG(uint8_t) wmask,
    RESP(uint64_t) rdata) {
    if ((addr & 7ULL) != 0ULL || addr + 7ULL >= isa_data_memory.size()) {
        std::printf("[FAIL] invalid aligned data address 0x%016llx\n",
                    static_cast<unsigned long long>(addr));
        std::exit(1);
    }

    rdata = 0;
    for (uint32_t lane = 0; lane < 8U; ++lane) {
        rdata |= static_cast<uint64_t>(isa_data_memory[static_cast<size_t>(addr + lane)]) << (lane * 8U);
    }

    if (write) {
        for (uint32_t lane = 0; lane < 8U; ++lane) {
            if ((wmask & static_cast<uint8_t>(1U << lane)) != 0U) {
                isa_data_memory[static_cast<size_t>(addr + lane)] =
                    static_cast<uint8_t>((wdata >> (lane * 8U)) & 0xffULL);
            }
        }
    }
}

QUERY(status, CoreStatus);
QUERY(registers, CoreRegisterFile);
QUERY(float_registers, CoreFloatRegisterFile);

SIMULATION() {
    struct IsaTest {
        std::string name;
        std::filesystem::path path;
        std::vector<uint32_t> instructions;
        uint64_t expected_instret;
        std::array<uint64_t, 32> expected_registers;
        std::array<uint64_t, 32> expected_float_registers;
        uint8_t expected_fflags;
        uint8_t expected_frm;
        std::vector<std::pair<uint64_t, uint8_t>> initial_memory;
        std::vector<std::pair<uint64_t, uint8_t>> expected_memory;
    };

    const char *directory_env = std::getenv("ISATEST_DIR");
    if (directory_env == nullptr || directory_env[0] == '\0') {
        std::printf("ISATEST_DIR is required and must name the directory containing instruction JSON tests\n");
        std::exit(2);
    }

    std::filesystem::path test_directory(directory_env);
    if (!std::filesystem::is_directory(test_directory)) {
        std::printf("ISATEST_DIR is not a directory: %s\n", test_directory.string().c_str());
        std::exit(2);
    }

    auto read_text = [](const std::filesystem::path &path) {
        std::ifstream input(path);
        if (!input) {
            throw std::runtime_error("cannot open " + path.string());
        }
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    };

    auto extract_container = [](const std::string &json, const std::string &key, char open, char close) {
        std::string quoted_key = "\"" + key + "\"";
        size_t key_pos = json.find(quoted_key);
        if (key_pos == std::string::npos) {
            throw std::runtime_error("missing JSON field " + key);
        }
        size_t begin = json.find(open, key_pos + quoted_key.size());
        if (begin == std::string::npos) {
            throw std::runtime_error("malformed JSON field " + key);
        }
        uint32_t depth = 0;
        bool in_string = false;
        bool escaped = false;
        for (size_t pos = begin; pos < json.size(); ++pos) {
            char ch = json[pos];
            if (in_string) {
                if (escaped) escaped = false;
                else if (ch == '\\') escaped = true;
                else if (ch == '"') in_string = false;
                continue;
            }
            if (ch == '"') in_string = true;
            else if (ch == open) ++depth;
            else if (ch == close) {
                --depth;
                if (depth == 0U) return json.substr(begin + 1, pos - begin - 1);
            }
        }
        throw std::runtime_error("unterminated JSON field " + key);
    };

    auto extract_name = [](const std::string &json) {
        std::regex expression("\\\"name\\\"\\s*:\\s*\\\"([^\\\"]+)\\\"");
        std::smatch match;
        if (!std::regex_search(json, match, expression)) {
            throw std::runtime_error("missing JSON string field name");
        }
        return match[1].str();
    };

    auto extract_u64 = [](const std::string &json, const std::string &key) {
        std::regex expression("\\\"" + key + "\\\"\\s*:\\s*([0-9]+)");
        std::smatch match;
        if (!std::regex_search(json, match, expression)) {
            throw std::runtime_error("missing JSON integer field " + key);
        }
        return static_cast<uint64_t>(std::stoull(match[1].str(), nullptr, 10));
    };

    auto parse_memory_object = [&](const std::string &json, const std::string &key, bool required) {
        std::vector<std::pair<uint64_t, uint8_t>> bytes;
        if (json.find("\"" + key + "\"") == std::string::npos) {
            if (required) throw std::runtime_error("missing JSON object " + key);
            return bytes;
        }
        std::string object = extract_container(json, key, '{', '}');
        std::regex entry("\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"\\s*:\\s*\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
        for (std::sregex_iterator it(object.begin(), object.end(), entry), end; it != end; ++it) {
            uint64_t addr = std::stoull((*it)[1].str(), nullptr, 0);
            uint64_t value = std::stoull((*it)[2].str(), nullptr, 0);
            if (addr >= isa_data_memory.size() || value > 0xffULL) {
                throw std::runtime_error("memory byte is out of range in field " + key);
            }
            bytes.emplace_back(addr, static_cast<uint8_t>(value));
        }
        return bytes;
    };

    std::vector<std::filesystem::path> test_paths;
    for (const auto &entry : std::filesystem::directory_iterator(test_directory)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            test_paths.push_back(entry.path());
        }
    }
    std::sort(test_paths.begin(), test_paths.end());
    if (test_paths.empty()) {
        std::printf("no .json tests found in %s\n", test_directory.string().c_str());
        std::exit(2);
    }

    uint32_t passed = 0;
    for (const auto &path : test_paths) {
        IsaTest test;
        test.path = path;
        test.expected_registers.fill(0);
        test.expected_float_registers.fill(0);
        test.expected_fflags = 0;
        test.expected_frm = 0;

        try {
            std::string json = read_text(path);
            test.name = extract_name(json);
            test.expected_instret = extract_u64(json, "expected_instret");

            std::string instruction_array = extract_container(json, "instructions", '[', ']');
            std::regex instruction_token("\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
            for (std::sregex_iterator it(instruction_array.begin(), instruction_array.end(), instruction_token), end;
                 it != end; ++it) {
                uint64_t word = std::stoull((*it)[1].str(), nullptr, 0);
                if (word > 0xffffffffULL) throw std::runtime_error("instruction word exceeds 32 bits");
                test.instructions.push_back(static_cast<uint32_t>(word));
            }
            if (test.instructions.empty() || test.instructions.size() > isa_instruction_memory.size()) {
                throw std::runtime_error("instruction list is empty or too large");
            }

            std::string register_object = extract_container(json, "expected_registers", '{', '}');
            std::regex register_entry("\\\"x([0-9]+)\\\"\\s*:\\s*\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
            std::array<bool, 32> register_seen{};
            for (std::sregex_iterator it(register_object.begin(), register_object.end(), register_entry), end;
                 it != end; ++it) {
                uint32_t index = static_cast<uint32_t>(std::stoul((*it)[1].str(), nullptr, 10));
                if (index >= 32U || register_seen[index]) throw std::runtime_error("invalid or duplicate register key");
                register_seen[index] = true;
                test.expected_registers[index] = std::stoull((*it)[2].str(), nullptr, 0);
            }
            for (uint32_t index = 0; index < 32U; ++index) {
                if (!register_seen[index]) throw std::runtime_error("expected_registers must contain x0 through x31");
            }
            if (test.expected_registers[0] != 0ULL) throw std::runtime_error("x0 expectation must be zero");

            if (json.find("\"expected_float_registers\"") != std::string::npos) {
                std::string float_register_object = extract_container(json, "expected_float_registers", '{', '}');
                std::regex float_register_entry("\\\"f([0-9]+)\\\"\\s*:\\s*\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
                std::array<bool, 32> float_register_seen{};
                for (std::sregex_iterator it(float_register_object.begin(), float_register_object.end(), float_register_entry), end;
                     it != end; ++it) {
                    uint32_t index = static_cast<uint32_t>(std::stoul((*it)[1].str(), nullptr, 10));
                    if (index >= 32U || float_register_seen[index]) {
                        throw std::runtime_error("invalid or duplicate float register key");
                    }
                    float_register_seen[index] = true;
                    test.expected_float_registers[index] = std::stoull((*it)[2].str(), nullptr, 0);
                }
                for (uint32_t index = 0; index < 32U; ++index) {
                    if (!float_register_seen[index]) {
                        throw std::runtime_error("expected_float_registers must contain f0 through f31");
                    }
                }
            }

            if (json.find("\"expected_fflags\"") != std::string::npos) {
                std::regex fflags_expression("\\\"expected_fflags\\\"\\s*:\\s*\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
                std::smatch fflags_match;
                if (!std::regex_search(json, fflags_match, fflags_expression)) {
                    throw std::runtime_error("malformed JSON field expected_fflags");
                }
                uint64_t parsed_fflags = std::stoull(fflags_match[1].str(), nullptr, 0);
                if (parsed_fflags > 0x1fULL) throw std::runtime_error("expected_fflags is out of range");
                test.expected_fflags = static_cast<uint8_t>(parsed_fflags);
            }
            if (json.find("\"expected_frm\"") != std::string::npos) {
                std::regex frm_expression("\\\"expected_frm\\\"\\s*:\\s*\\\"(0x[0-9a-fA-F]+|[0-9]+)\\\"");
                std::smatch frm_match;
                if (!std::regex_search(json, frm_match, frm_expression)) {
                    throw std::runtime_error("malformed JSON field expected_frm");
                }
                uint64_t parsed_frm = std::stoull(frm_match[1].str(), nullptr, 0);
                if (parsed_frm > 7ULL) throw std::runtime_error("expected_frm is out of range");
                test.expected_frm = static_cast<uint8_t>(parsed_frm);
            }

            test.initial_memory = parse_memory_object(json, "initial_memory", false);
            test.expected_memory = parse_memory_object(json, "expected_memory", false);
        } catch (const std::exception &error) {
            std::printf("[FAIL] %s: JSON error: %s\n", path.string().c_str(), error.what());
            std::exit(1);
        }

        isa_instruction_memory.fill(0x00000013U);
        isa_data_memory.fill(0);
        for (size_t index = 0; index < test.instructions.size(); ++index) {
            isa_instruction_memory[index] = test.instructions[index];
        }
        for (const auto &[addr, value] : test.initial_memory) {
            isa_data_memory[static_cast<size_t>(addr)] = value;
        }

        sim_reset();
        constexpr uint64_t MAX_TEST_CYCLES = 2000;
        uint64_t elapsed = 0;
        bool failed = false;
        while (elapsed < MAX_TEST_CYCLES) {
            CoreStatus before = status();
            if (before.error_pending) {
                std::printf("[FAIL] %s: core error code=%u pc=0x%016llx inst=0x%08x value=0x%016llx\n",
                            test.name.c_str(), before.error_code,
                            static_cast<unsigned long long>(before.error_pc), before.error_inst,
                            static_cast<unsigned long long>(before.error_value));
                failed = true;
                break;
            }
            if (before.instret_count >= test.expected_instret) break;
            sim_nextcycle();
            ++elapsed;
        }

        CoreStatus final_status = status();
        if (!failed && final_status.instret_count != test.expected_instret) {
            std::printf("[FAIL] %s: timeout/instret mismatch got=%llu expected=%llu\n",
                        test.name.c_str(),
                        static_cast<unsigned long long>(final_status.instret_count),
                        static_cast<unsigned long long>(test.expected_instret));
            failed = true;
        }

        CoreRegisterFile actual_registers = registers();
        for (uint32_t index = 0; index < 32U && !failed; ++index) {
            if (actual_registers[index] != test.expected_registers[index]) {
                std::printf("[FAIL] %s: x%u got=0x%016llx expected=0x%016llx\n",
                            test.name.c_str(), index,
                            static_cast<unsigned long long>(actual_registers[index]),
                            static_cast<unsigned long long>(test.expected_registers[index]));
                failed = true;
            }
        }
        CoreFloatRegisterFile actual_float_registers = float_registers();
        for (uint32_t index = 0; index < 32U && !failed; ++index) {
            if (actual_float_registers[index] != test.expected_float_registers[index]) {
                std::printf("[FAIL] %s: f%u got=0x%016llx expected=0x%016llx\n",
                            test.name.c_str(), index,
                            static_cast<unsigned long long>(actual_float_registers[index]),
                            static_cast<unsigned long long>(test.expected_float_registers[index]));
                failed = true;
            }
        }
        if (!failed && final_status.fflags != test.expected_fflags) {
            std::printf("[FAIL] %s: fflags got=0x%02x expected=0x%02x\n",
                        test.name.c_str(), final_status.fflags, test.expected_fflags);
            failed = true;
        }
        if (!failed && final_status.frm != test.expected_frm) {
            std::printf("[FAIL] %s: frm got=0x%02x expected=0x%02x\n",
                        test.name.c_str(), final_status.frm, test.expected_frm);
            failed = true;
        }
        for (const auto &[addr, expected] : test.expected_memory) {
            if (!failed && isa_data_memory[static_cast<size_t>(addr)] != expected) {
                std::printf("[FAIL] %s: memory[0x%llx] got=0x%02x expected=0x%02x\n",
                            test.name.c_str(), static_cast<unsigned long long>(addr),
                            isa_data_memory[static_cast<size_t>(addr)], expected);
                failed = true;
            }
        }

        if (failed) std::exit(1);
        ++passed;
        std::printf("[PASS] %-8s cycles=%llu instret=%llu\n",
                    test.name.c_str(),
                    static_cast<unsigned long long>(final_status.cycle_count),
                    static_cast<unsigned long long>(final_status.instret_count));
    }

    std::printf("all RV64IMFD JSON tests passed: %u/%zu\n", passed, test_paths.size());
}
