#pragma once
#include "game/player_messages.h"
#include <array>
namespace OpenBlood2
{
    // PlayerObj::gCharacterValues and BloodClientShell::SetCharacter.
    // Solo defaults; the retail multiplayer skin table is separate below.
    // Animation-driven body dimensions remain authoritative. The last four rows are the
    // Nightmares add-on's multiplayer characters (`_ADDON` CHARACTER_M_CULTIST..PROPHET), as the
    // add-on OBJECT.LTO table holds them; they play only in a Nightmares network game.
    struct CharacterProfile
    {
        const char* model;
        const char* skin;
        const char* sound_root;
        float height, eye;
        DBYTE strength, speed, resistance, magic;
        char hands;
        bool female; // Original CPlayerObj::IsFemale: Ophelia and Gabriella only.
        float crouch_eye = 12;
    };
    // The Chosen. Characters from here on exist only in the Nightmares edition's multiplayer.
    inline constexpr unsigned chosen_characters = 4;
    inline constexpr std::array<CharacterProfile, 8> character_profiles{
        {{"Models\\Characters\\Caleb.abc", "Skins\\Characters\\Caleb1.dtx", "sounds\\chosen\\caleb", 82, 36, 5, 3, 3, 1,
          'C', false},
         {"Models\\Characters\\Ophelia.abc", "Skins\\Characters\\Ophelia.dtx", "sounds\\chosen\\ophelia", 76, 32, 2, 5,
          1, 4, 'O', true},
         {"Models\\Characters\\Ishmael.abc", "Skins\\Characters\\Ishmael.dtx", "sounds\\chosen\\ishmael", 82, 36, 1, 3,
          3, 5, 'I', false},
         {"Models\\Characters\\Gabriella.abc", "Skins\\Characters\\Gabriella.dtx", "sounds\\chosen\\gabriella", 88, 42,
          5, 1, 5, 1, 'G', true},
         // The original builds the sound root from the name ("sounds\\chosen\\M_Cultist"). The add-on ships
         // no such folder, so these characters' CAnim_Sound player sounds stay silent as in the original.
         {"Models_ao\\Characters_ao\\m_cultist1_bb.abc", "Skins\\Enemies\\m_cultist1.dtx", "sounds\\chosen\\M_Cultist", 82,
          36, 5, 3, 3, 1, 'C', false},
         {"Models_ao\\Characters_ao\\f_cultist1_bb.abc", "Skins\\Enemies\\f_cultist1.dtx", "sounds\\chosen\\F_Cultist", 76,
          32, 2, 5, 1, 4, 'O', false},
         {"Models_ao\\Characters_ao\\SoulDrudge_bb.abc", "Skins\\Enemies\\SoulDrudge.dtx", "sounds\\chosen\\SoulDrudge",
          85, 38, 1, 3, 3, 5, 'C', false, 14},
         {"Models_ao\\Characters_ao\\Prophet_bb.abc", "Skins\\Enemies\\Prophet.dtx", "sounds\\chosen\\Prophet", 81, 35, 5,
          1, 5, 1, 'I', false, 11}}};
    inline const CharacterProfile* character_profile(unsigned character)
    {
        return character < character_profiles.size() ? &character_profiles[character] : nullptr;
    }
    // The characters a game may use: the add-on ones only in a Nightmares network game.
    inline bool character_available(unsigned character, bool network, bool addon)
    {
        return character < chosen_characters || (network && addon && character < character_profiles.size());
    }
    // Original PlayerObj::gCharacterSkins. The first entry stays the default solo skin.
    inline constexpr std::array<std::array<const char*, 7>, 8> character_skins{
        {{{"Skins\\Characters\\Caleb1.dtx", "Skins\\Characters\\CalMULTI_R.dtx", "Skins\\Characters\\CalMULTI_B.dtx",
           "Skins\\Characters\\CalMULTI_G.dtx", "Skins\\Characters\\CalMULTI_Y.dtx", "Skins\\Characters\\CalTEAM_B.dtx",
           "Skins\\Characters\\CalTEAM_R.dtx"}},
         {{"Skins\\Characters\\Ophelia.dtx", "Skins\\Characters\\OphMULTI_R.dtx", "Skins\\Characters\\OphMULTI_B.dtx",
           "Skins\\Characters\\OphMULTI_G.dtx", "Skins\\Characters\\OphMULTI_Y.dtx", "Skins\\Characters\\OphTEAM_B.dtx",
           "Skins\\Characters\\OphTEAM_R.dtx"}},
         {{"Skins\\Characters\\Ishmael.dtx", "Skins\\Characters\\IshMULTI_R.dtx", "Skins\\Characters\\IshMULTI_B.dtx",
           "Skins\\Characters\\IshMULTI_G.dtx", "Skins\\Characters\\IshMULTI_Y.dtx", "Skins\\Characters\\IshTEAM_B.dtx",
           "Skins\\Characters\\IshTEAM_R.dtx"}},
         {{"Skins\\Characters\\Gabriella.dtx", "Skins\\Characters\\GabMULTI_R.dtx", "Skins\\Characters\\GabMULTI_B.dtx",
           "Skins\\Characters\\GabMULTI_G.dtx", "Skins\\Characters\\GabMULTI_Y.dtx", "Skins\\Characters\\GabTEAM_B.dtx",
           "Skins\\Characters\\GabTEAM_R.dtx"}},
         {{"Skins\\Enemies\\m_cultist1.dtx", "Skins_ao\\Enemies_ao\\m_Cultist5.dtx", "Skins_ao\\Enemies_ao\\m_Cultist4.dtx",
           "Skins_ao\\Enemies_ao\\m_Cultist6.dtx", "Skins\\Enemies\\m_cultist3.dtx", "Skins_ao\\Enemies_ao\\mc_team_b.dtx",
           "Skins_ao\\Enemies_ao\\mc_team_r.dtx"}},
         {{"Skins\\Enemies\\f_cultist1.dtx", "Skins\\Enemies\\f_cultist1.dtx", "Skins\\Enemies\\f_cultist1.dtx",
           "Skins\\Enemies\\f_cultist1.dtx", "Skins\\Enemies\\f_cultist1.dtx", "Skins_ao\\Enemies_ao\\fc_team_b.dtx",
           "Skins_ao\\Enemies_ao\\fc_team_r.dtx"}},
         {{"Skins\\Enemies\\souldrudge.dtx", "Skins\\Enemies\\souldrudge.dtx", "Skins\\Enemies\\souldrudge.dtx",
           "Skins\\Enemies\\souldrudge.dtx", "Skins\\Enemies\\souldrudge.dtx", "Skins_ao\\Enemies_ao\\sd_team_b.dtx",
           "Skins_ao\\Enemies_ao\\sd_team_r.dtx"}},
         {{"Skins\\Enemies\\prophet.dtx", "Skins\\Enemies\\prophet.dtx", "Skins\\Enemies\\prophet.dtx",
           "Skins\\Enemies\\prophet.dtx", "Skins\\Enemies\\prophet.dtx", "Skins_ao\\Enemies_ao\\p_team_b.dtx",
           "Skins_ao\\Enemies_ao\\p_team_r.dtx"}}}};
    inline const char* character_skin(unsigned character, unsigned skin)
    {
        return character < character_skins.size() && skin < character_skins[character].size()
                   ? character_skins[character][skin]
                   : nullptr;
    }
    inline bool select_character(unsigned character, PlayerInit& output)
    {
        const auto* p = character < chosen_characters ? character_profile(character) : nullptr;
        if (!p)
            return false;
        output = {};
        output.character = DBYTE(character);
        output.strength = p->strength;
        output.speed = p->speed;
        output.resistance = p->resistance;
        output.magic = p->magic;
        return true;
    }
} // namespace OpenBlood2
