// Private visual fixture. StartFile reads the selected character from +0x41
// in the disposable game file. Its production implementation stays in charge
// of the entrance, player state, flight and transitions.
extern "C" unsigned char data_0209caa0[];
extern "C" void _ZN8SaveData17SetCharacterIntroEi(int);

namespace wing {
bool mario = false, launched = false, overflow = false;
int before = -1, selected = -1;
std::uint64_t entered_tick = 0, picture_frame = 0;
unsigned first_update = 0, count = 0;
struct Row {
    unsigned update, scene;
    int level, area, character, y;
    bool player, control, locked, dialogue;
};
Row rows[512];

void start() {
    before = data_0209caa0[0x41];
    if (mario) {
        _ZN8SaveData17SetCharacterIntroEi(tour::kMario);
        data_0209caa0[0x41] = tour::kMario;
    }
    selected = data_0209caa0[0x41];
    launched = true;
    sm64ds_test_game_start_file(31, -1);
}

void observe(const tour::Observation& o) {
    if (!launched) return;
    const Row row{o.updates,o.scene,o.level,o.area,o.character,o.y,o.player,o.control,o.pause_locked,o.dialogue};
    const auto& last = rows[count ? count - 1 : 0];
    if (!count || o.updates - last.update >= 15 || row.scene != last.scene ||
        row.level != last.level || row.player != last.player || row.area != last.area ||
        row.character != last.character || row.control != last.control ||
        row.locked != last.locked || row.dialogue != last.dialogue) {
        if (count == sizeof(rows) / sizeof(*rows)) overflow = true;
        else rows[count++] = row;
    }
    if (o.scene != 3 || !o.player || o.level != 31) {
        entered_tick = 0;
        return;
    }
    if (!entered_tick) {
        entered_tick = svcGetSystemTick();
        first_update = o.updates;
    }
    const unsigned age = o.updates - first_update;
    if (!picture_frame && (age == 6 || age == 12 || age == 24) && sm64ds_fresh_native_report_pause(1)) {
        std::uint64_t frame = 0;
        if (sm64ds_forge_lcd_pair(31, "entrada-vuelo", entered_tick, frame)) picture_frame = frame;
        sm64ds_fresh_native_report_pause(0);
    }
}

bool save() {
    auto* f = std::fopen(FT_OUTPUT "/wing.csv", "wb");
    if (!f) return false;
    bool ok = std::fputs("update,scene,level,area,character,y,player,control,pause_locked,dialogue,"
                         "file_character_before,file_character_at_start,picture_frame\n",f) >= 0;
    for (unsigned i = 0; i < count && ok; ++i) {
        const auto& r = rows[i];
        ok = std::fprintf(f,"%u,%u,%d,%d,%d,%d,%u,%u,%u,%u,%d,%d,%llu\n",r.update,r.scene,
                          r.level,r.area,r.character,r.y,unsigned(r.player),unsigned(r.control),
                          unsigned(r.locked),unsigned(r.dialogue),before,selected,
                          static_cast<unsigned long long>(picture_frame)) >= 0;
    }
    return std::fclose(f) == 0 && ok && count && !overflow;
}
}
