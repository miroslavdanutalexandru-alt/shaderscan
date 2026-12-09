// shaderscan back end "rpcs3": RPCS3's Vulkan shader cache (raw\<hash>.fp/.vp + pipelines\vulkan\<ver>\*.bin).
// SPDX-License-Identifier: GPL-2.0-only
// For ports that embed RPCS3's renderer (Resistance 2 / 3). Moved verbatim out of shaderscan.cpp; its output is
// byte-identical to the single-back-end tool (checked against R2/R3 fresh + learn runs and --verify).
#include "backend.h"

#include "rpcs3_cache.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#if __has_include("../profiles/r3_profile.inc")
#include "../profiles/r3_profile.inc"
#define SHADERSCAN_HAVE_R3 1
#endif
#if __has_include("../profiles/r2_profile.inc")
#include "../profiles/r2_profile.inc"
#define SHADERSCAN_HAVE_R2 1
#endif

namespace fs = std::filesystem;

namespace shaderscan
{
	namespace
	{
		const char* const* embedded_profile(const std::string& name)
		{
#ifdef SHADERSCAN_HAVE_R2
			if (name == "r2") return k_profile_r2;
#endif
#ifdef SHADERSCAN_HAVE_R3
			if (name == "r3" || name == "generic") return k_profile_r3;
#endif
			(void)name;
			return nullptr;
		}

		std::string guess_profile(const shaderscan_opts& o)
		{
			// PARAM.SFO TITLE / TITLE_ID first, then path names
			const std::string s = read_sfo_title(o.game_dir);
			for (const char* id : { "bcus98103", "bces00226" })
				if (s.find(id) != std::string::npos) return "r2";
			for (const char* id : { "bcus98176", "bces01118" })
				if (s.find(id) != std::string::npos) return "r3";
			if (s.find("resistance 2") != std::string::npos) return "r2";
			if (s.find("resistance 3") != std::string::npos) return "r3";

			const std::string p = lower(std::string(o.game_dir ? o.game_dir : "") + "|" + (o.eboot ? o.eboot : "") + "|" + (o.out_dir ? o.out_dir : ""));
			if (p.find("resistance2") != std::string::npos || p.find("bces00226") != std::string::npos || p.find("bcus98103") != std::string::npos)
				return "r2";
			if (p.find("resistance3") != std::string::npos) return "r3";
			return "generic";
		}

		// ---- variant generation -----------------------------------------------------------------------------------

		struct fp_state
		{
			u32 ctrl = 0, td = 0, tcc = 0;
			u16 lighting = 0;
			u8 mrt = 1;
			bool operator==(const fp_state&) const = default;
		};

		struct entry
		{
			int rank;
			size_t order;
			size_t fp, vp;
			u32 vp_output;
			fp_state st;
			int props;
		};

		// texture-dimension combinations for a referenced-texture mask, most likely first
		std::vector<u32> td_combos(u16 mask, const profile& p, int max_combos)
		{
			struct unit_opts { int unit; std::vector<std::pair<u32, double>> dims; };
			std::vector<unit_opts> units;
			u32 primary = 0;
			for (int u = 0; u < 16; u++)
			{
				if (!(mask & (1u << u))) continue;
				const u64 total = p.dims[u][1] + p.dims[u][2] + p.dims[u][3];
				unit_opts uo{ u, {} };
				if (!total) uo.dims.push_back({ 1, 1.0 });
				else
				{
					for (u32 k = 1; k < 4; k++)
						if (p.dims[u][k] && double(p.dims[u][k]) / double(total) >= 0.15) uo.dims.push_back({ k, double(p.dims[u][k]) / double(total) });
					std::stable_sort(uo.dims.begin(), uo.dims.end(), [](auto& a, auto& b) { return a.second > b.second; });
					if (uo.dims.empty()) uo.dims.push_back({ 1, 1.0 });
				}
				primary |= uo.dims[0].first << (u * 2);
				units.push_back(std::move(uo));
			}
			std::vector<u32> out{ primary };
			std::vector<std::pair<double, u32>> alts;
			for (const auto& uo : units)
				for (size_t i = 1; i < uo.dims.size(); i++)
					alts.push_back({ uo.dims[i].second, (primary & ~(3u << (uo.unit * 2))) | (uo.dims[i].first << (uo.unit * 2)) });
			std::stable_sort(alts.begin(), alts.end(), [](auto& a, auto& b) { return a.first > b.first; });
			for (const auto& a : alts)
			{
				if (int(out.size()) >= max_combos) break;
				out.push_back(a.second);
			}
			return out;
		}

		// RSXGraphEngine.cpp sets these two fragment-control bits from state at draw time, so one program meets
		// them in several combinations: TEXTURE_FORMAT_CONVERT when a bound texture needs a format remap (SNORM, sRGB,
		// BX2 with format features, renormalisation), EMULATE_DEPTH_COMPARE for a polygon draw with depth func EQUAL.
		constexpr u32 ctrl_texture_format_convert = 0x04000000u;
		constexpr u32 ctrl_emulate_depth_compare = 0x08000000u;
		constexpr u32 ctrl_runtime_bits = ctrl_texture_format_convert | ctrl_emulate_depth_compare;

		struct pick
		{
			int index;        // template whose props are used
			u32 ctrl_hi;
			bool sibling;     // added for ctrl_runtime_bits (no BX2 forcing: the bit is what differs)
		};

		// The K most used templates, then the profile's other templates that differ from one of them only in
		// ctrl_runtime_bits (same centroid / MRT): combinations seen in play, with their own learned state (so
		// EMULATE_DEPTH_COMPARE comes with the depth-EQUAL pass's state). EMULATE_DEPTH_COMPARE-only siblings are cheap
		// and always taken. A TEXTURE_FORMAT_CONVERT sibling adds a variant to every textured program, so it is taken only
		// when it was used at least half as often as the least used base template.
		// in the stamp: caches written before these variants existed are rescanned by --check
		constexpr const char* k_ctrl_rev = "ctrlvar 2";
		// Extra templates per fragment program from its pass class (W lines): the class's most used templates that the
		// global top K + siblings did not already pick.
		constexpr int k_class_variants = 2;

		std::vector<pick> pick_templates(const std::vector<state_template>& list, int K, bool textured)
		{
			std::vector<pick> out;
			for (int ti = 0; ti < K && ti < int(list.size()); ti++) out.push_back({ ti, list[size_t(ti)].ctrl_hi, false });
			const size_t base = out.size();
			u64 wmin = ~0ull;
			for (size_t b = 0; b < base; b++) wmin = std::min(wmin, list[size_t(out[b].index)].weight);
			for (size_t b = 0; b < base; b++)
			{
				const state_template& t = list[size_t(out[b].index)];
				for (int j = 0; j < int(list.size()); j++)
				{
					const state_template& s = list[size_t(j)];
					const u32 d = s.ctrl_hi ^ t.ctrl_hi;
					if (!d || (d & ~ctrl_runtime_bits) || s.centroid != t.centroid || s.mrt != t.mrt) continue;
					if ((d & ctrl_texture_format_convert) && (!textured || s.weight * 2 < wmin)) continue;
					const bool dup = std::any_of(out.begin(), out.end(), [&](const pick& p)
					{
						const state_template& o = list[size_t(p.index)];
						return p.ctrl_hi == s.ctrl_hi && o.centroid == s.centroid && o.mrt == s.mrt;
					});
					if (!dup) out.push_back({ j, s.ctrl_hi, true });
				}
			}
			return out;
		}

		pipeline_record make_record(const vertex_program& vp, u32 vp_output, const fragment_program& fp, const fp_state& st, const props_blob& props)
		{
			pipeline_record r;
			std::memset(&r, 0, sizeof(r));
			r.vertex_program_hash = vp.hash;
			r.fragment_program_hash = fp.hash;
			std::memcpy(r.props, props.data(), props_size);
			r.pipeline_storage_hash = props_hash(r.props);
			r.vp_ctrl1 = vp_output;
			for (int u = 0; u < 4; u++)
				if (vp.textures & (1u << u)) r.vp_texture_dimensions |= 1u << (u * 2);
			std::memcpy(r.vp_instruction_mask, vp.instruction_mask, sizeof(r.vp_instruction_mask));
			r.vp_base_address = vp.base;
			r.vp_entry = vp.entry;
			size_t i = 0;
			for (; i < vp.jump_table.size() && i < 32; i++) r.vp_jump_table[i] = vp.jump_table[i];
			if (i < 32) r.vp_jump_table[i] = 0xFFFF;
			r.fp_ctrl = st.ctrl;
			r.fp_texture_dimensions = st.td;
			r.fp_texcoord_control = st.tcc;
			r.fp_lighting_flags = st.lighting;
			r.fp_mrt_count = st.mrt;
			return r;
		}

		// Written under <out>\shaderscan.tmp then renamed into place, so a killed run never leaves a truncated cache
		// file where RPCS3 would load it.
		constexpr const char* tmp_dir_name = "shaderscan.tmp";

		bool write_bytes(const fs::path& tmp_dir, const fs::path& p, const void* data, size_t n, const fs::file_time_type* mtime = nullptr)
		{
			const fs::path tmp = tmp_dir / p.filename();
			{
				std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
				if (!f || !f.write(static_cast<const char*>(data), std::streamsize(n))) return false;
			}
			std::error_code ec;
			if (mtime) fs::last_write_time(tmp, *mtime, ec);
			fs::rename(tmp, p, ec);
			if (!ec) return true;
			fs::remove(tmp, ec);
			return false;
		}

		// ---- the port's settings that change pipeline keys ------------------------------------------------------------
		// R2/R3 (r2rsx_bridge.cpp): an upscaler (RSX_FSR > 0) or R2_MSAA=0 sets RPCS3's antialiasing_level to none, so no
		// surface is multisampled and no fragment state carries ROP_MULTISAMPLED; otherwise rpcs3_config.yml's MSAA
		// decides. R2_HIGHP_Z changes the depth format, so the render pass in every pipeline key. Frame generation, the
		// upscaler preset, resolution, fps cap and audio change neither.
		constexpr u32 ctrl_rop_multisampled = 0x10000000u;

		struct port_keys
		{
			bool msaa = true;
			bool highp_z = false;
			std::string line() const { return std::string("keys msaa=") + (msaa ? "1" : "0") + " highp_z=" + (highp_z ? "1" : "0"); }
		};

		void read_bat_vars(const fs::path& p, std::map<std::string, std::string>& env)
		{
			std::ifstream f(p);
			for (std::string l; std::getline(f, l);)
			{
				size_t i = l.find_first_not_of(" \t");
				if (i == std::string::npos || lower(l.substr(i, 4)) != "set ") continue;
				std::string kv = l.substr(i + 4);
				kv.erase(0, kv.find_first_not_of(" \t"));
				if (!kv.empty() && kv.front() == '"')
				{
					const size_t q = kv.find('"', 1);
					kv = kv.substr(1, q == std::string::npos ? std::string::npos : q - 1);
				}
				const size_t eq = kv.find('=');
				if (eq == std::string::npos || eq == 0) continue;
				std::string k = kv.substr(0, eq);
				if (k.rfind("CHILD_", 0) == 0) k = k.substr(6);
				env[k] = kv.substr(eq + 1);
			}
		}

		// port_native_parse_bool (the bridge's penv_bool): 1/on/true/yes, 0/off/false/no, any case; else -1
		int parse_bool(std::string v)
		{
			v = lower(v);
			v.erase(0, v.find_first_not_of(" \t"));
			v.erase(v.find_last_not_of(" \t") + 1);
			if (v == "1" || v == "on" || v == "true" || v == "yes") return 1;
			if (v == "0" || v == "off" || v == "false" || v == "no") return 0;
			return -1;
		}

		// The port root: out = <port>\shadercache\rpcs3\shaders_cache, else --game (an --out elsewhere, e.g. a test
		// scan). Written to the stamp so --check (which only knows --out) reads the same settings.
		fs::path port_keys_root(const fs::path& out, const char* game_dir)
		{
			std::error_code ec;
			fs::path root = fs::absolute(out, ec).parent_path().parent_path().parent_path();
			auto has_settings = [&](const fs::path& r)
			{ return fs::exists(r / "settings.bat", ec) || fs::exists(r / "run.bat", ec) || fs::exists(r / "rpcs3_config.yml", ec); };
			if (!has_settings(root) && game_dir && *game_dir && has_settings(to_path(game_dir))) root = fs::absolute(to_path(game_dir), ec);
			return root;
		}

		// settings.bat / run.bat win over this process's environment, which wins over rpcs3_config.yml.
		port_keys read_port_keys_at(const fs::path& root)
		{
			std::map<std::string, std::string> bat;
			read_bat_vars(root / "run.bat", bat);
			read_bat_vars(root / "settings.bat", bat);
			auto get = [&](const char* k) -> std::string
			{
				if (auto it = bat.find(k); it != bat.end()) return it->second;
				const char* v = std::getenv(k);
				return v ? v : "";
			};
			port_keys k;
			const std::string fsr = get("RSX_FSR"), msaa = lower(get("R2_MSAA"));
			const int hz = parse_bool(get("R2_HIGHP_Z"));
			bool cfg_msaa = true, cfg_hz = false;
			{
				std::ifstream y(root / "rpcs3_config.yml");
				for (std::string l; std::getline(y, l);)
				{
					const size_t i = l.find_first_not_of(" \t");
					if (i == std::string::npos) continue;
					if (l.compare(i, 5, "MSAA:") == 0 && lower(l).find("disabled") != std::string::npos) cfg_msaa = false;
					static const char hzk[] = "Force High Precision Z buffer:";
					if (l.compare(i, sizeof(hzk) - 1, hzk) == 0) cfg_hz = parse_bool(l.substr(i + sizeof(hzk) - 1)) == 1;
				}
			}
			if (std::atoi(fsr.c_str()) > 0) k.msaa = false;
			else if (!msaa.empty()) k.msaa = !(msaa == "0" || msaa == "off" || msaa == "none");
			else k.msaa = cfg_msaa;
			k.highp_z = hz >= 0 ? hz != 0 : cfg_hz;
			return k;
		}

		port_keys read_port_keys(const fs::path& out, const char* game_dir = nullptr) { return read_port_keys_at(port_keys_root(out, game_dir)); }

		// ---- alpha to coverage --------------------------------------------------------------------------------------
		// RSXGraphEngine.cpp: a draw with the guest's alpha-to-coverage on and a single-sample surface (always, with MSAA
		// off) gets RSX_SHADER_CONTROL_ALPHA_TO_COVERAGE, which the shader emulates; on a multisampled surface the host
		// does it (pipeline_props ms.alphaToCoverageEnable) and the fragment key has no such bit. Which programs the game
		// draws with A2C is known from pipeline records only: recorded play and the port's shared list
		// (tools\pipeline_seed.bin, port_r2seed.h), which a new player has too.
		constexpr u32 ctrl_alpha_to_coverage = 0x01000000u;
		constexpr size_t props_a2c_offset = 424; // vk::pipeline_props: ms (VkPipelineMultisampleStateCreateInfo, +384) .alphaToCoverageEnable

		bool record_uses_a2c(const pipeline_record& r)
		{
			u32 host = 0;
			std::memcpy(&host, r.props + props_a2c_offset, sizeof(host));
			return (r.fp_ctrl & ctrl_alpha_to_coverage) || host;
		}

		// PORT_SHADER_SEED_FILE (settings.bat / run.bat, then the environment) or <port>\tools\pipeline_seed.bin
		fs::path seed_file(const fs::path& root)
		{
			std::map<std::string, std::string> bat;
			read_bat_vars(root / "run.bat", bat);
			read_bat_vars(root / "settings.bat", bat);
			std::string v;
			if (auto it = bat.find("PORT_SHADER_SEED_FILE"); it != bat.end()) v = it->second;
			else if (const char* e = std::getenv("PORT_SHADER_SEED_FILE")) v = e;
			if (v.empty()) return root / "tools" / "pipeline_seed.bin";
			const fs::path p = to_path(v.c_str());
			return p.is_absolute() ? p : root / p;
		}

		// A depth-EQUAL polygon draw gets EMULATE_DEPTH_COMPARE; TEXTURE_FORMAT_CONVERT then depends on the formats of the
		// textures the material binds, so one program meets the EQUAL pass both with and without it. The profile's
		// EQUAL template is the common EMULATE_DEPTH_COMPARE | TEXTURE_FORMAT_CONVERT one; programs that pipeline records
		// show drawn with EMULATE_DEPTH_COMPARE and no TEXTURE_FORMAT_CONVERT also get that sibling.
		bool record_edc_plain(const pipeline_record& r)
		{
			return (r.fp_ctrl & (ctrl_emulate_depth_compare | ctrl_texture_format_convert)) == ctrl_emulate_depth_compare;
		}

		// "PORTPSD1", u32 record size, u32 count, char subdir[32], count x { char name[80]; u8 data[record size]; }
		std::vector<pipeline_record> seed_records(const fs::path& root)
		{
			std::vector<pipeline_record> out;
			std::ifstream f(seed_file(root), std::ios::binary);
			if (!f) return out;
			const std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			constexpr size_t header = 8 + 4 + 4 + 32, name_len = 80;
			if (b.size() < header || b.compare(0, 8, "PORTPSD1") != 0) return out;
			u32 size = 0, count = 0;
			std::memcpy(&size, b.data() + 8, 4);
			std::memcpy(&count, b.data() + 12, 4);
			if (size != sizeof(pipeline_record)) return out;
			size_t pos = header;
			for (u32 i = 0; i < count && pos + name_len + size <= b.size(); i++, pos += name_len + size)
			{
				pipeline_record r;
				std::memcpy(&r, b.data() + pos + name_len, size);
				out.push_back(r);
			}
			return out;
		}

		std::set<u64> seed_programs(const fs::path& root, bool (*pred)(const pipeline_record&))
		{
			std::set<u64> out;
			for (const auto& r : seed_records(root))
				if (pred(r)) out.insert(r.fragment_program_hash);
			return out;
		}

		// Texture dimensions: RPCS3 leaves a referenced unit at 0 when the material binds no texture there
		// (RSXGraphEngine.cpp, !tex.enabled()), and a unit's 2D / cube / 3D type is the material's. The profile only has
		// per-unit type counts, so the texture-dimension words pipeline records show for a program (shared list, and
		// recorded play unless --learn -) are added to its combinations.
		void add_record_td(std::map<u64, std::set<u32>>& m, const pipeline_record& r)
		{
			if (r.fp_shadow_textures || r.fp_redirected_textures || r.fp_multisampled_textures) return;
			m[r.fragment_program_hash].insert(r.fp_texture_dimensions);
		}

		std::map<u64, std::set<u32>> seed_tds(const fs::path& root)
		{
			std::map<u64, std::set<u32>> m;
			for (const auto& r : seed_records(root)) add_record_td(m, r);
			return m;
		}

		// in the stamp: --check rescans when the shared list's texture-dimension words change; no line without a list
		std::string td_line(const fs::path& root)
		{
			const auto m = seed_tds(root);
			if (m.empty()) return {};
			u64 h = 1469598103934665603ull;
			size_t n = 0;
			for (const auto& [fp, tds] : m)
				for (u32 t : tds) { h ^= fp; h *= 1099511628211ull; h ^= t; h *= 1099511628211ull; n++; }
			char b[64];
			std::snprintf(b, sizeof(b), "tdrec v1 %zu %016llX", n, static_cast<unsigned long long>(h));
			return b;
		}

		// in the stamp: --check rescans when the shared list's A2C programs change (only used with MSAA off); v2 = 1.0.9 centroid variants
		std::string a2c_line(const port_keys& k, const fs::path& root)
		{
			if (k.msaa) return "a2c -";
			const std::set<u64> s = seed_programs(root, record_uses_a2c);
			u64 h = 1469598103934665603ull;
			for (u64 x : s) { h ^= x; h *= 1099511628211ull; }
			char b[64];
			std::snprintf(b, sizeof(b), "a2c v2 %zu %016llX", s.size(), static_cast<unsigned long long>(h));
			return b;
		}

		// in the stamp: --check rescans when the shared list's EQUAL-pass-without-format-convert programs change; no line
		// when it has none (R2), so those caches are not rescanned for nothing
		std::string edc_line(const fs::path& root)
		{
			const std::set<u64> s = seed_programs(root, record_edc_plain);
			if (s.empty()) return {};
			u64 h = 1469598103934665603ull;
			for (u64 x : s) { h ^= x; h *= 1099511628211ull; }
			char b[64];
			std::snprintf(b, sizeof(b), "edc v1 %zu %016llX", s.size(), static_cast<unsigned long long>(h));
			return b;
		}

		// The END-only fragment program (one NOP|END slot): games bind it for depth-only draws, but 16 bytes are too
		// little to tell it apart from data, so discovery never finds it
		const u8 end_only_fp[16] = { 0x00, 0x01 };

		bool seed_has_end_only_fp(const fs::path& root)
		{
			return seed_programs(root, [](const pipeline_record&) { return true; }).count(fp_hash(end_only_fp, sizeof(end_only_fp))) != 0;
		}

		// in the stamp: a cache scanned before the shared list referenced it is rescanned; no line otherwise
		std::string endfp_line(const fs::path& root)
		{
			return seed_has_end_only_fp(root) ? "endfp v1" : std::string();
		}

		class rpcs3_backend final : public backend
		{
			std::string version;
			int K = 6, N = 1, TD = 2, KC = k_class_variants;
			cache_contents existing, recorded, learned_cache;
			const cache_contents* learn = nullptr;
			bool no_learn = false;
			profile prof;
			port_keys keys;
			fs::path keys_root;
			std::set<u64> a2c_programs; // drawn with alpha to coverage (recorded play, shared list); empty with MSAA on
			size_t a2c_from_seed = 0;
			std::set<u64> edc_plain_programs; // drawn in the EQUAL pass without TEXTURE_FORMAT_CONVERT (recorded play, shared list)
			std::map<u64, std::set<u32>> record_tds; // texture-dimension words per program (recorded play, shared list)

		public:
			const char* name() const override { return "rpcs3"; }

			int begin(backend_ctx& c) override
			{
				const shaderscan_opts& o = c.o;
				const fs::path& out = c.out;
				version = o.cache_version && *o.cache_version ? o.cache_version : "v1.95";
				K = o.variants > 0 ? o.variants : 6;
				N = o.props > 0 ? o.props : 1;
				TD = o.td_max > 0 ? o.td_max : 2;
				KC = o.class_variants > 0 ? o.class_variants : o.class_variants < 0 ? 0 : k_class_variants;

				// ---- existing cache + state profile
				read_cache(out, version, existing);
				// Entries written by earlier runs (manifest) are not recorded gameplay: keep them out of learning, pairing
				// and coverage, otherwise a rerun would learn from its own output.
				{
					std::set<std::string> generated;
					std::ifstream m(out / manifest_name);
					for (std::string l; std::getline(m, l);)
					{
						const size_t slash = l.find_last_of('/');
						if (l.size() > 2 && slash != std::string::npos) generated.insert(l.substr(slash + 1));
					}
					auto hex_of = [](u64 h, const char* ext) { char b[40]; std::snprintf(b, sizeof(b), "%llX.%s", static_cast<unsigned long long>(h), ext); return std::string(b); };
					for (size_t i = 0; i < existing.records.size(); i++)
						if (!generated.count(existing.record_names[i]))
						{
							recorded.records.push_back(existing.records[i]);
							recorded.record_names.push_back(existing.record_names[i]);
							recorded.pipeline_names.insert(existing.record_names[i]);
						}
					for (u64 h : existing.raw_fp) if (!generated.count(hex_of(h, "fp"))) recorded.raw_fp.insert(h);
					for (u64 h : existing.raw_vp) if (!generated.count(hex_of(h, "vp"))) recorded.raw_vp.insert(h);
					recorded.any = !recorded.records.empty();
				}
				no_learn = o.learn_dir && std::strcmp(o.learn_dir, "-") == 0;
				learn = &recorded;
				if (o.learn_dir && *o.learn_dir && !no_learn)
				{
					read_cache(to_path(o.learn_dir), version, learned_cache);
					learn = &learned_cache;
				}
				std::string prof_name = o.profile && *o.profile && std::strcmp(o.profile, "auto") != 0 ? o.profile : guess_profile(o);
				profile base;
				if (const char* const* lines = embedded_profile(prof_name))
				{
					if (!parse_profile(lines, base)) return c.fail("embedded profile '%s' is corrupt", prof_name.c_str());
					if (prof_name == "generic") std::memset(base.dims, 0, sizeof(base.dims));
				}
				prof = base;
				if (!no_learn && learn->records.size() >= 100) prof = merge_profiles(learn_profile(*learn), base);
				if (prof.empty() || prof.props.empty()) return c.fail("no state profile: build with profiles\\*.inc or pass --learn <cache>");
				keys_root = port_keys_root(out, o.game_dir);
				keys = read_port_keys_at(keys_root);
				if (!keys.msaa)
				{
					// no multisampled surface in this setup: those templates' entries would never be asked for
					size_t dropped = 0;
					for (auto* list : { &prof.textured, &prof.untextured })
					{
						const size_t n = list->size();
						list->erase(std::remove_if(list->begin(), list->end(), [](const state_template& t) { return (t.ctrl_hi & ctrl_rop_multisampled) != 0; }), list->end());
						dropped += n - list->size();
					}
					c.log("MSAA off (upscaler, R2_MSAA or rpcs3_config.yml): %zu multisampled templates skipped\n", dropped);

					a2c_programs = seed_programs(keys_root, record_uses_a2c);
					a2c_from_seed = a2c_programs.size();
					for (const cache_contents* cc : { static_cast<const cache_contents*>(&recorded), learn })
						for (const auto& r : cc->records)
							if (!no_learn && record_uses_a2c(r)) a2c_programs.insert(r.fragment_program_hash);
					c.log("alpha to coverage: %zu fragment programs drawn with A2C (%zu from the shared list), emulated-A2C variants added\n",
						a2c_programs.size(), a2c_from_seed);
				}
				edc_plain_programs = seed_programs(keys_root, record_edc_plain);
				{
					const size_t from_seed = edc_plain_programs.size();
					for (const cache_contents* cc : { static_cast<const cache_contents*>(&recorded), learn })
						for (const auto& r : cc->records)
							if (!no_learn && record_edc_plain(r)) edc_plain_programs.insert(r.fragment_program_hash);
					c.log("depth-EQUAL pass: %zu fragment programs drawn without format conversion (%zu from the shared list)\n", edc_plain_programs.size(), from_seed);
				}
				record_tds = seed_tds(keys_root);
				{
					const size_t from_seed = record_tds.size();
					if (!no_learn)
						for (const cache_contents* cc : { static_cast<const cache_contents*>(&recorded), learn })
							for (const auto& r : cc->records) add_record_td(record_tds, r);
					c.log("texture dimensions: %zu fragment programs with recorded dimension words (%zu from the shared list)\n", record_tds.size(), from_seed);
				}
				c.log("profile: %s%s, %zu textured / %zu untextured templates, %zu pipeline states\n", prof_name.c_str(),
					(!no_learn && learn->records.size() >= 100) ? " + learned" : "", prof.textured.size(), prof.untextured.size(), prof.props.size());
				return 0;
			}

			int finish(backend_ctx& c, program_set& progs) override
			{
				const shaderscan_opts& o = c.o;
				const fs::path& out = c.out;
				shaderscan_result& res = c.r;

				// ---- coverage against the recorded cache
				const cache_contents& eval = no_learn ? recorded : *learn;
				res.cache_fp = unsigned(eval.raw_fp.size());
				res.cache_vp = unsigned(eval.raw_vp.size());
				for (u64 h : eval.raw_fp) res.cache_fp_covered += progs.fp_index.count(h) ? 1u : 0u;
				for (u64 h : eval.raw_vp) res.cache_vp_covered += progs.vp_index.count(h) ? 1u : 0u;

				// partners learned from recorded pipelines (fp -> most used vp, vp -> most used fp)
				std::unordered_map<u64, std::map<u64, unsigned>> fp_vp, vp_fp;
				for (const auto& r : learn->records)
				{
					fp_vp[r.fragment_program_hash][r.vertex_program_hash]++;
					vp_fp[r.vertex_program_hash][r.fragment_program_hash]++;
				}
				auto best = [](const std::map<u64, unsigned>& m) { u64 b = 0; unsigned n = 0; for (auto& [h, k] : m) if (k > n) { n = k; b = h; } return b; };

				// ---- variants
				// The global top K (+ runtime-bit siblings), then up to KC templates the program's pass class (its static
				// control bits: a KIL program gets its alpha-test / A2C passes, a depth-export one its own pass) was drawn
				// with in recorded play and the global picks missed. Without class weights (old profiles): none.
				const std::vector<pick> picks_tex = pick_templates(prof.textured, K, true), picks_untex = pick_templates(prof.untextured, K, false);
				std::map<std::pair<bool, u32>, std::vector<pick>> class_picks;
				auto by_class = [&](bool textured, u32 cls) -> const std::vector<pick>&
				{
					auto [it, fresh] = class_picks.try_emplace({ textured, cls });
					if (fresh)
					{
						const std::vector<state_template>& list = textured ? prof.textured : prof.untextured;
						std::vector<pick>& out = it->second;
						out = textured ? picks_tex : picks_untex;
						std::vector<std::pair<u64, int>> ranked;
						for (int j = 0; j < int(list.size()); j++)
							if (auto w = list[size_t(j)].class_weight.find(cls); w != list[size_t(j)].class_weight.end() && w->second) ranked.push_back({ w->second, j });
						std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
						int added = 0;
						for (const auto& [w, j] : ranked)
						{
							if (added >= KC) break;
							const state_template& s = list[size_t(j)];
							const bool dup = std::any_of(out.begin(), out.end(), [&](const pick& p)
							{
								const state_template& o = list[size_t(p.index)];
								return p.ctrl_hi == s.ctrl_hi && o.centroid == s.centroid && o.mrt == s.mrt;
							});
							if (!dup) { out.push_back({ j, s.ctrl_hi, false }); added++; }
						}
					}
					return it->second;
				};
				std::vector<entry> entries;
				std::vector<std::vector<fp_state>> fp_states(progs.fps.size());
				size_t rr_vp = 0;
				for (size_t fi = 0; fi < progs.fps.size(); fi++)
				{
					const fragment_program& fp = progs.fps[fi];
					const bool textured = fp.textures != 0;
					const bool a2c = a2c_programs.count(fp.hash) != 0;
					const bool edc_plain = edc_plain_programs.count(fp.hash) != 0;
					std::vector<u32> tds = textured ? td_combos(fp.textures, prof, TD) : std::vector<u32>{ 0 };
					if (auto it = record_tds.find(fp.hash); textured && it != record_tds.end())
						for (u32 t : it->second)
							if (std::find(tds.begin(), tds.end(), t) == tds.end()) tds.push_back(t);
					size_t vi;
					if (auto it = fp_vp.find(fp.hash); it != fp_vp.end() && progs.vp_index.count(best(it->second))) vi = progs.vp_index[best(it->second)];
					else vi = rr_vp++ % progs.vps.size();
					for (const auto& hs : fp.states)
					{
						const std::vector<state_template>& list = textured ? prof.textured : prof.untextured;
						const std::vector<pick>& picks = by_class(textured, hs.shader_ctrl & fp_class_mask);
						for (int ti = 0; ti < int(picks.size()); ti++)
						{
							const state_template& t = list[size_t(picks[size_t(ti)].index)];
							fp_state st;
							st.ctrl = hs.shader_ctrl | picks[size_t(ti)].ctrl_hi;
							if (!picks[size_t(ti)].sibling && textured && fp.bx2) st.ctrl |= ctrl_texture_format_convert;
							st.tcc = hs.texcoord_mask;
							st.lighting = t.centroid ? u16(hs.centroid_mask << 1) : 0;
							st.mrt = t.mrt;
							// ei 1: the same EQUAL pass without TEXTURE_FORMAT_CONVERT (record_edc_plain)
							const bool edc_sib = edc_plain && (st.ctrl & (ctrl_emulate_depth_compare | ctrl_texture_format_convert)) == (ctrl_emulate_depth_compare | ctrl_texture_format_convert);
							for (int ei = 0; ei < (edc_sib ? 2 : 1); ei++)
							for (int pj = 0; pj < N && pj < int(t.props.size()); pj++)
								for (size_t ci = 0; ci < tds.size(); ci++)
									for (int ai = 0; ai < (a2c ? 2 : 1); ai++)
									{
										// ai 1: the same pass with the shader-emulated alpha to coverage of a single-sample surface. The
										// guest enables A2C only on its multisampled surfaces and RPCS3 keys centroid on the guest surface's
										// AA mode (RSXGraphEngine.cpp), so an A2C draw always carries the program's centroid mask, also
										// when the host renders with one sample.
										fp_state sv = st;
										sv.td = tds[ci];
										if (ei) sv.ctrl &= ~ctrl_texture_format_convert;
										if (ai)
										{
											sv.ctrl |= ctrl_alpha_to_coverage;
											sv.lighting = u16(hs.centroid_mask << 1);
											if (sv.ctrl == st.ctrl && sv.lighting == st.lighting) continue;
										}
										if (std::find(fp_states[fi].begin(), fp_states[fi].end(), sv) == fp_states[fi].end()) fp_states[fi].push_back(sv);
										entries.push_back({ int((ti * N + pj) * int(tds.size()) + int(ci)), fi, fi, vi, progs.vps[vi].output_mask, sv, t.props[size_t(pj)] });
									}
						}
					}
				}
				// every vertex program (and output mask) at least once, ahead of everything else
				size_t rr_fp = 0;
				for (size_t vi = 0; vi < progs.vps.size(); vi++)
				{
					const vertex_program& vp = progs.vps[vi];
					size_t fi;
					if (auto it = vp_fp.find(vp.hash); it != vp_fp.end() && progs.fp_index.count(best(it->second))) fi = progs.fp_index[best(it->second)];
					else fi = rr_fp++ % progs.fps.size();
					const fragment_program& fp = progs.fps[fi];
					const auto& list = fp.textures ? prof.textured : prof.untextured;
					if (list.empty() || fp_states[fi].empty()) continue;
					for (u32 mask : vp.output_masks) entries.push_back({ -1, vi, fi, vi, mask, fp_states[fi][0], list[0].props[0] });
				}
				for (const auto& s : fp_states) res.fp_variants += unsigned(s.size());

				// cached pipelines whose exact fragment state is generated
				for (const auto& r : eval.records)
				{
					res.cache_pipelines++;
					auto it = progs.fp_index.find(r.fragment_program_hash);
					if (it == progs.fp_index.end() || r.fp_shadow_textures || r.fp_redirected_textures || r.fp_multisampled_textures) continue;
					const fp_state st{ r.fp_ctrl, r.fp_texture_dimensions, r.fp_texcoord_control, r.fp_lighting_flags, r.fp_mrt_count };
					const auto& v = fp_states[it->second];
					if (std::find(v.begin(), v.end(), st) != v.end()) res.cache_fp_state_hits++;
				}

				// first-use order for the preload: VP coverage, then by template rank, engine (EBOOT) programs before levels
				std::stable_sort(entries.begin(), entries.end(), [](const entry& a, const entry& b) { return a.rank != b.rank ? a.rank < b.rank : a.order < b.order; });

				// ---- write
				const fs::path raw = out / "raw";
				const fs::path pipes = out / "pipelines" / "vulkan" / version;
				std::error_code ec;
				if (!o.dry_run)
				{
					fs::create_directories(raw, ec);
					fs::create_directories(pipes, ec);
					fs::remove_all(out / tmp_dir_name, ec); // leftovers of a killed run
					fs::create_directories(out / tmp_dir_name, ec);
					if (!fs::is_directory(pipes) || !fs::is_directory(out / tmp_dir_name)) return c.fail("cannot create %s", u8str(pipes).c_str());
				}
				const fs::path tmp = out / tmp_dir_name;
				std::ofstream manifest;
				if (!o.dry_run) manifest.open(out / manifest_name, std::ios::app);

				std::unordered_set<std::string> names;
				std::vector<std::pair<pipeline_record, std::string>> todo;
				for (const auto& e : entries)
				{
					pipeline_record r = make_record(progs.vps[e.vp], e.vp_output, progs.fps[e.fp], e.st, prof.props[size_t(e.props)]);
					std::string name = record_file_name(r);
					if (!names.insert(name).second) continue;
					if (existing.pipeline_names.count(name))
					{
						res.entries_existing++;
						continue;
					}
					todo.emplace_back(r, std::move(name));
				}
				res.entries_total = unsigned(todo.size() + res.entries_existing);

				// mtimes: after every recorded pipeline (those reflect real first use), 32 entries per second in order
				const auto now = fs::file_time_type::clock::now();
				const auto span = std::chrono::seconds(todo.size() / 32 + 1);
				auto t_base = now - span;
				if (existing.any && existing.newest + std::chrono::seconds(1) > t_base) t_base = existing.newest + std::chrono::seconds(1);

				std::unordered_set<u64> raw_done;
				unsigned n = 0;
				for (const auto& [r, name] : todo)
				{
					if (!o.dry_run)
					{
						const fragment_program& fp = progs.fps[progs.fp_index[r.fragment_program_hash]];
						const vertex_program& vp = progs.vps[progs.vp_index[r.vertex_program_hash]];
						char hn[40];
						if (raw_done.insert(fp.hash).second && !existing.raw_fp.count(fp.hash))
						{
							std::snprintf(hn, sizeof(hn), "%llX.fp", static_cast<unsigned long long>(fp.hash));
							if (!fs::exists(raw / hn, ec))
							{
								manifest << "R raw/" << hn << std::endl; // listed before it exists, so a kill never orphans a file
								if (!write_bytes(tmp, raw / hn, fp.ucode.data(), fp.ucode.size())) return c.fail("cannot write %s", u8str(raw / hn).c_str());
							}
						}
						if (raw_done.insert(vp.hash ^ 0x5650ull).second && !existing.raw_vp.count(vp.hash))
						{
							std::snprintf(hn, sizeof(hn), "%llX.vp", static_cast<unsigned long long>(vp.hash));
							if (!fs::exists(raw / hn, ec))
							{
								manifest << "R raw/" << hn << std::endl;
								if (!write_bytes(tmp, raw / hn, vp.data.data(), vp.data.size() * 4)) return c.fail("cannot write %s", u8str(raw / hn).c_str());
							}
						}
						const fs::path pp = pipes / name;
						const fs::file_time_type mt = t_base + std::chrono::seconds(n / 32);
						manifest << "P pipelines/vulkan/" << version << "/" << name << std::endl;
						if (!write_bytes(tmp, pp, &r, sizeof(r), &mt)) return c.fail("cannot write %s", u8str(pp).c_str());
					}
					res.entries_written++;
					if ((++n & 63) == 0) c.step("write", n, unsigned(todo.size()));
				}
				c.step("write", n, unsigned(todo.size()));

				// The END-only fragment program, written only when the shared list references it; the game's start-up
				// preload then builds those exact records.
				{
					const u64 h = fp_hash(end_only_fp, sizeof(end_only_fp));
					if (seed_has_end_only_fp(keys_root) && !progs.fp_index.count(h) && !existing.raw_fp.count(h))
					{
						char hn[40];
						std::snprintf(hn, sizeof(hn), "%llX.fp", static_cast<unsigned long long>(h));
						if (!o.dry_run && !fs::exists(raw / hn, ec))
						{
							manifest << "R raw/" << hn << std::endl;
							if (!write_bytes(tmp, raw / hn, end_only_fp, sizeof(end_only_fp))) return c.fail("cannot write %s", u8str(raw / hn).c_str());
						}
						c.log("END-only fragment program %s: referenced by the shared list, written\n", hn);
					}
				}

				if (!o.dry_run)
				{
					manifest.close();
					fs::remove_all(tmp, ec);
					// last: its presence means every entry above is on disk
					const fs::path st_tmp = out / "shaderscan.stamp.tmp";
					{
						std::ofstream stamp(st_tmp, std::ios::trunc);
						stamp << "shaderscan " << SHADERSCAN_VERSION << "\nfp " << res.fp_programs << "\nvp " << res.vp_programs << "\nvariants " << res.fp_variants
							  << "\nentries " << res.entries_total << "\n" << k_ctrl_rev << "\n" << keys.line() << "\n" << a2c_line(keys, keys_root) << "\n";
						if (const std::string e = edc_line(keys_root); !e.empty()) stamp << e << "\n";
						if (const std::string e = td_line(keys_root); !e.empty()) stamp << e << "\n";
						if (const std::string e = endfp_line(keys_root); !e.empty()) stamp << e << "\n";
						stamp << "root " << u8str(keys_root) << "\n";
					}
					fs::rename(st_tmp, out / stamp_name, ec);
					if (ec) return c.fail("cannot write %s", u8str(out / stamp_name).c_str());
				}
				return 0;
			}

			int clean(backend_ctx& c) override
			{
				const fs::path& out = c.out;
				std::ifstream m(out / manifest_name);
				std::vector<std::string> lines;
				for (std::string l; std::getline(m, l);) if (l.size() > 2) lines.push_back(l);
				m.close();
				std::error_code ec;
				unsigned n = 0;
				for (const auto& l : lines)
				{
					fs::remove(out / fs::path(l.substr(2)), ec);
					if ((++n & 255) == 0) c.step("clean", n, unsigned(lines.size()));
				}
				fs::remove(out / manifest_name, ec);
				fs::remove(out / stamp_name, ec);
				c.step("clean", n, unsigned(lines.size()));
				c.log("removed %u generated files\n", n);
				return 0;
			}

			int needs_run(const fs::path& out) const override
			{
				std::ifstream f(out / stamp_name);
				std::string tool, l;
				int ver = 0;
				if (!(f >> tool >> ver) || ver != SHADERSCAN_VERSION) return 1;
				bool rev = false;
				std::string stamped_keys, stamped_a2c, stamped_edc, stamped_td, stamped_endfp, root_line;
				while (std::getline(f, l))
				{
					if (l == "nothing-found") return 0;
					if (l == k_ctrl_rev) rev = true;
					if (l.rfind("keys ", 0) == 0) stamped_keys = l;
					if (l.rfind("a2c ", 0) == 0) stamped_a2c = l;
					if (l.rfind("edc ", 0) == 0) stamped_edc = l;
					if (l.rfind("tdrec ", 0) == 0) stamped_td = l;
					if (l.rfind("endfp ", 0) == 0) stamped_endfp = l;
					if (l.rfind("root ", 0) == 0) root_line = l.substr(5);
				}
				// --check only knows --out: read the settings of the root the run used (--game for an --out elsewhere)
				std::error_code ec;
				const bool have_root = !root_line.empty() && fs::is_directory(to_path(root_line.c_str()), ec);
				const fs::path root = have_root ? to_path(root_line.c_str()) : port_keys_root(out, nullptr);
				const port_keys now = read_port_keys_at(root);
				const bool same_keys = stamped_keys == now.line() && stamped_a2c == a2c_line(now, root) && stamped_edc == edc_line(root) && stamped_td == td_line(root) && stamped_endfp == endfp_line(root);
				// a changed anti-aliasing / depth setting changes the keys the game asks for: rescan
				return rev && same_keys ? 0 : 1;
			}

			int verify(const shaderscan_opts& o, const fs::path& dir, std::FILE* rep) override
			{
				const std::string ver = o.cache_version && *o.cache_version ? o.cache_version : "v1.95";
				const verify_report v = verify_cache(dir, ver);
				std::fprintf(rep, "verify %s (pipelines\\vulkan\\%s)\n", u8str(dir).c_str(), ver.c_str());
				std::fprintf(rep, "  pipeline files %u: accepted by the loader %u, wrong size %u, raw program missing %u\n", v.files, v.accepted, v.bad_size,
					v.missing_raw);
				std::fprintf(rep, "  keys re-derived from content: %u file names disagree; %u programs fail analysis; %u bad jump tables\n", v.bad_name,
					v.bad_program, v.bad_jump_table);
				std::fprintf(rep, "  raw: %u fp, %u vp, %u unreferenced\n", v.raw_fp, v.raw_vp, v.raw_unreferenced);
				for (const auto& e : v.examples) std::fprintf(rep, "  ! %s\n", e.c_str());
				std::fprintf(rep, "%s\n", v.ok() ? "OK" : "FAILED");
				return v.ok() ? 0 : 1;
			}

			int invalid_files(const shaderscan_opts& o, const fs::path& dir, std::vector<fs::path>& out) override
			{
				const std::string ver = o.cache_version && *o.cache_version ? o.cache_version : "v1.95";
				out = verify_cache(dir, ver).invalid;
				return 0;
			}

			int emit_profile(const shaderscan_opts& o, std::FILE* f, const char* symbol) override
			{
				const char* src = o.learn_dir ? o.learn_dir : o.out_dir;
				if (!src) return -1;
				const std::string ver = o.cache_version && *o.cache_version ? o.cache_version : "v1.95";
				cache_contents cache;
				read_cache(to_path(src), ver, cache);
				const profile p = learn_profile(cache);
				shaderscan::emit_profile(p, f, symbol);
				std::printf("profile: %llu pipelines, %zu textured / %zu untextured templates, %zu states",
					static_cast<unsigned long long>(p.records), p.textured.size(), p.untextured.size(), p.props.size());
				return 0;
			}
		};
	}

	std::unique_ptr<backend> make_rpcs3_backend()
	{
		return std::make_unique<rpcs3_backend>();
	}
}
