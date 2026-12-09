#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct FighterMove {
    std::string state;
    int startup, lastActive, lastFrame, onBlock;
    int dir, button, reach, damage, reachY;
    bool whiffsCrouching = false;
    std::vector<std::string> hitCancels;
    std::vector<std::string> blockCancels;
};

struct RecordedCombo {
    std::string sample, starter, hitCredit;
    int target, heat, objectives;
    size_t openerHold, firstFollowup;
    std::vector<uint16_t> frames;
};

struct FighterPlan {
    std::map<std::string, FighterMove> moves;
    std::vector<RecordedCombo> combos;

    const FighterMove* Move(const char* state) const {
        auto it = moves.find(state);
        return it == moves.end() ? nullptr : &it->second;
    }

    const RecordedCombo* Combo(const std::string& starter, int target, int heat,
                               const char* credit = nullptr, bool shortRoute = false) const {
        const RecordedCombo* best = nullptr;
        for (const auto& c : combos) {
            if (c.starter != starter || c.target != target || c.heat * 100 > heat) continue;
            if (credit && c.hitCredit != credit && c.starter != credit) continue;
            if (!best || c.heat > best->heat || (c.heat == best->heat &&
                (shortRoute ? c.objectives < best->objectives : c.objectives > best->objectives))) best = &c;
        }
        return best;
    }

    const FighterMove* Starter(int distance, int availableFrames, bool crouching, int heat, bool neutral,
                               int retreatPerFrame = 0, int* maxReach = nullptr) const {
        const FighterMove* best = nullptr;
        int bestScore = -100000;
        if (maxReach) *maxReach = 0;
        for (const auto& entry : moves) {
            const FighterMove& m = entry.second;
            if (!m.button || m.startup > availableFrames) continue;
            const auto* c = Combo(m.state, crouching, heat);
            if (crouching && m.whiffsCrouching && !c) continue;
            if (neutral && (m.onBlock < -9 || (m.onBlock == 999 && !c))) continue;
            const int reach = m.reach - retreatPerFrame * m.startup;
            if (maxReach) *maxReach = (std::max)(*maxReach, reach);
            if (reach < distance) continue;
            const int score = (c ? 450 : (!m.hitCancels.empty() ? 150 : 0)) +
                (std::min)(m.damage, 1800) / 4 - m.startup * (neutral ? 24 : 8);
            if (score > bestScore) { best = &m; bestScore = score; }
        }
        return best;
    }

    bool Read(std::istream& file) {
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::string type;
            std::getline(row, type, '\t');
            if (type == "M") {
                FighterMove m{};
                std::getline(row, m.state, '\t');
                if (!(row >> m.startup >> m.lastActive >> m.lastFrame >> m.onBlock
                          >> m.dir >> m.button >> m.reach >> m.damage >> m.reachY) || m.state.empty() || m.state.size() > 32 || m.startup <= 0 ||
                    m.reach <= 0 || m.dir < 0 || m.dir > 9 || (m.button != 0 && m.button != 16 &&
                    m.button != 32 && m.button != 64 && m.button != 128)) return false;
                std::string link;
                if (!row.eof() && row.get() != '\t') return false;
                while (std::getline(row, link, '\t')) {
                    if (link == "standing-only") { m.whiffsCrouching = true; continue; }
                    if (link.compare(0, 2, "B:") == 0) m.blockCancels.push_back(link.substr(2));
                    if (link.compare(0, 2, "B:") == 0 || link.compare(0, 2, "H:") == 0) link.erase(0, 2);
                    m.hitCancels.push_back(link);
                }
                if (!moves.emplace(m.state, m).second) return false;
            } else if (type == "T") {
                RecordedCombo c{};
                std::getline(row, c.sample, '\t');
                std::getline(row, c.starter, '\t');
                std::getline(row, c.hitCredit, '\t');
                if (!(row >> c.target >> c.heat >> c.objectives) ||
                    !Move(c.starter.c_str()) || c.heat < 0 || c.heat > 100 || c.objectives < 2 ||
                    c.target < 0 || c.target > 2) return false;
                int word, count;
                char colon;
                while (row >> std::ws && !row.eof()) {
                    if (!(row >> word >> colon >> count) || colon != ':' || word < 0 || word > 255 ||
                        (word & 15) < 1 || (word & 15) > 9 || count < 1 || count > 4096 ||
                        c.frames.size() + count > 4096) return false;
                    c.frames.insert(c.frames.end(), count, static_cast<uint16_t>(word));
                }
                if (c.frames.size() < 2 || !(c.frames.front() & 240)) return false;
                const int opener = c.frames.front() & 240;
                c.openerHold = 0;
                while (c.openerHold < c.frames.size() && (c.frames[c.openerHold] & opener)) ++c.openerHold;
                // Don't skip the beginning of a motion when a late active frame connects.
                c.firstFollowup = 1;
                while (c.firstFollowup < c.frames.size()) {
                    const int w = c.frames[c.firstFollowup];
                    if ((w & 240) && (c.firstFollowup >= c.openerHold || (w & 240) != opener)) break;
                    if ((w & 15) != 5 && (w & 15) != (c.frames.front() & 15)) break;
                    ++c.firstFollowup;
                }
                combos.push_back(std::move(c));
            } else return false;
        }
        return file.eof() && !moves.empty();
    }
};
