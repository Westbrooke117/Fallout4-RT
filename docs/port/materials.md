# Metal in a game without a metal channel (`F4RHI_METAL`)

Version 1.3. State: built, off by default, tried in the game. Its reflections are a feature of their own (`F4RHI_RTREFLECT=metal`,
[`rt_reflections.md`](rt_reflections.md) section 9).

## What was missing

The game's G-buffer holds gloss and specular strength, but nothing that says "this is metal". The light shaders therefore treat steel
as they treat painted wood: a flat body colour under diffuse light and a weak, white highlight. Metal has next to no body colour and
reflects strongly, in its own colour.

## How metal is found

1. **Once for each material file, as the game reads it** (`rhi/materials/metal.inl`, `metalrules.h`). The file already says enough, asked in
   this order: the reflection image it names ("metal", "chrome", "bronze" ... or "glass", "eye", "mud"), then the template it was
   made from, then the words in its texture's path. Hair, decals, blended materials and living things are never metal. A short list of corrections
   (`kNever`) names materials that carry a metal template or a metal's reflection and are not metal. The rules run on whatever
   the installation holds, mods included; no list of the game's files is shipped or needed.
2. **The answer travels in the albedo target's alpha.** That channel is the material's "light from behind", which metal has none of
   (0 in 99 of 100 such files). Values 224 to 235 of 255 mean: plain, tinted (copper, bronze, brass, gold) or polished, and
   how strongly the material is told to shine; 236: metal that keeps its look; 237 to 240: a weapon, with the same four steps.
   Another material's own value that would read as a mark is moved to 223.
3. **Per pixel, in the composite** (`rhi/lighting/metal.hlsli`): a metal material still has rust, paint and dirt on it. A pixel counts as bare
   metal as far as it shines, has no colour of its own and is not pale (bare metal is painted dark in this game).

## What is done with it

- It keeps 35 % of its body colour under diffuse light. (Not 0: what it would mirror of its surroundings is not always traced.)
- It reflects 60 % head-on (polished 75 %), in its own colour, for the lamps' and the sun's highlights and for the cube map alike.
  The gain over what the lights had computed is limited to 5.
- **Weapons reflect as strongly as their own maps say** (since 31 December 2026), 60 % at most. See the next section.
- Ray Reconstruction's guides (`rr_guides.hlsl`) get the same split, or the model would clean metal as if it were paint.

Needs `F4RHI_GGX`. An executable other than the expected one: the log says "NOT available" and nothing changes.

## Weapons

The first version gave every bare metal pixel the same 60 %. Weapons came out too white: a pistol of blackened steel (the 10mm's paint is at 0.14
of 1, and its maps tell it to shine a third as strongly as they could) looked like aluminium. Worked out from the materials and textures of the 422 metal weapon parts, light from
everywhere, ours against the original game's own formula:

| | before | now |
|---|---|---|
| all weapon parts, middle one | 1.8 times as bright | 1.02 times |
| one part in ten | more than 3.9 times | more than 1.8 times |
| 10mm pistol, body | 2.2 times | 1.08 times |

Now a weapon's reflectance is what the original reflects: its lobe, 0.2 x strength, and its cube map, 3 x strength x sqrt(gloss - 0.3), times 0.3, the mean brightness of
the reflection image nearly all weapons name. Together: strength x (0.2 + 0.9 x sqrt(gloss - 0.3)). What is reflected is still the traced surroundings, in the metal's colour.
Metal outside weapons was measured the same way: typically 1.2 times the original. It is unchanged.

## Switches

| switch | default | what |
|---|---|---|
| `F4RHI_METAL` | 0 | 1: on (options window, page "Reflections", row "Metal surfaces"; after a restart) |
| `F4RHI_METAL_AMOUNT` | 100 | how much of the change is made, % |
| `F4RHI_METAL_BODY` | 35 | what bare metal keeps of its body colour, % |
| `F4RHI_METAL_F0` | 60 | what it reflects head-on, % |
| `F4RHI_METAL_GAIN` | 5 | how many times brighter a highlight may get |
| `F4RHI_METAL_GUNS` | 1 | 0: weapons reflect as all other metal does, as up to version 1.4.3 (to compare) |
| `F4RHI_METAL_VIEW` | 0 | 1: the picture shows how much metal every pixel is (a test view) |

All but the first are read again all the time.

## Checks

- `rhi/materials/test.ps1`: the rules and the file reader, without the game.
- `rhi/lighting/test/build_composite.ps1`: the composite with and without marks; without marks the picture is unchanged.
- In the game the log counts what was judged. Mass Fusion's lobby: "816 material files read: 195 metal, 10 tinted, 1 polished, 610 not (0 could not be read)".
