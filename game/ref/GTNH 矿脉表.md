# GTNH 矿脉表（Ore Generation 参考）

- 数据来源：<https://wiki.gtnewhorizons.com/index.php?title=Ore_Generation&action=raw>（MediaWiki 原始 wikitext，经 web_fetch 抓取）
- 维度归属交叉校验：GT5U 源码 `OreMixes.java`（<https://github.com/GTNewHorizons/GT5-Unofficial/blob/master/src/main/java/gregtech/api/enums/OreMixes.java>）中的 `.enableInDim(...)` / `.heightRange(...)` / `.weight(...)` / `.density(...)` / `.size(...)`
- 抓取日期：2026-11-22
- 解析结果：GTNH **118 条矿脉 / 共 118 条解析成功**（0 条缺失）；其中主世界（Overworld）21 条

## 读表说明

- GT5U 矿脉模型：每条矿脉高 **9 格**，主矿（Primary）占据**上部 4 层**，副矿（Secondary）占**下部 4 层**，夹层矿（Between）占**中部 4 层**，零散矿（Sporadic）以低概率散布在**全部 9 层**。
- `高度` 为矿脉生成的高度范围（Y 轴，min–max），`权重` 为 wiki 给出的权重值；**权重越高越常见**。Olenite、Ferberite 两条在源码中有两个权重（主维度 / 另一维度变体），表中记为 `15 / 60`、`10 / 60`。
- `维度/火箭等级` 列：`无` 表示 wiki 的 Rocket 列为 None（不需要火箭，即可在主世界/下界/末地/暮色森林一带出现），`T1`–`T9` 为官方给出的**最低火箭等级**；`OW·` 前缀表示该矿脉在 GT5U 源码中确实注册于**主世界**，`N维` 为该矿脉在源码里启用的维度总数（含主世界与各星球）。
- 主世界判定以 GT5U 源码 `.enableInDim(OW)` 为准，**不是** wiki 的 Rocket 列（Rocket=None 的 38 条里只有部分在主世界）。
- 暮色森林（Twilight Forest）使用 `.heightRangeOverride(...)` 调整过高度以避免挖穿虚空，本表高度列为常规高度范围。
- 原表矿石名统一以 ` Ore` 结尾，下方表格已去掉该后缀；括号内的 `(F)`/`(Cd)`/`(Br)`/`(Ra)` 等为变体标记，保留。

## 一、全部矿脉（118 条）

| 矿脉 | Primary | Secondary | Between | Sporadic | 高度 | 权重 | 维度/火箭等级 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Lignite Coal | Lignite Coal | Lignite Coal | Lignite Coal | Coal | 80–210 | 160 | OW·无·2维 |
| Magnetite | Magnetite | Magnetite | Iron | Vanadium Magnetite | 60–180 | 160 | OW·无·9维 |
| Magnetite & Gold | Magnetite | Magnetite | Vanadium Magnetite | Gold | 30–60 | 160 | OW·无·14维 |
| Brown Limonite & Iron | Brown Limonite | Yellow Limonite | Banded Iron | Malachite | 10–40 | 120 | OW·无·10维 |
| Sulfur | Sulfur | Sulfur | Pyrite | Sphalerite | 5–20 | 100 | 无·8维 |
| Basaltic Mineral Sand | Basaltic Mineral Sand | Granitic Mineral Sand | Fullers Earth | Gypsum | 50–60 | 80 | OW·无·5维 |
| Cassiterite Sand & Tin | Cassiterite Sand | Garnet Sand | Asbestos | Diatomite | 50–60 | 80 | OW·无·3维 |
| Chalcopyrite & Copper | Chalcopyrite | Iron | Pyrite | Copper | 5–60 | 80 | OW·无·11维 |
| Chalcopyrite & Vermiculite | Chalcopyrite | Vermiculite | Cassiterite | Alunite | 80–200 | 80 | OW·无·1维 |
| Coal | Coal | Coal | Coal | Lignite Coal | 30–80 | 80 | OW·无·2维 |
| Nether Quartz | Nether Quartz | Nether Quartz | Nether Quartz | Quartzite | 40–80 | 80 | 无·3维 |
| Tetrahedrite | Tetrahedrite | Tetrahedrite | Copper | Stibnite | 80–120 | 70 | 无·12维 |
| Almandine & Sapphire | Almandine | Pyrope | Sapphire | Green Sapphire | 10–25 | 60 | 无·2维 |
| Apatite | Apatite | Apatite | Tricalcium Phosphate | Pyrochlore | 40–60 | 60 | OW·无·3维 |
| Bentonite & Olivine | Bentonite | Magnesite | Olivine | Glauconite | 10–25 | 60 | 无·8维 |
| Kaolinite | Kaolinite | Zeolite | Fullers Earth | Glauconite Sand | 50–70 | 60 | OW·无·3维 |
| Redstone | Redstone | Redstone | Ruby | Cinnabar | 5–40 | 60 | OW·无·10维 |
| Rock Salt & Salt | Rock Salt | Salt | Lepidolite | Spodumene | 50–70 | 50 | OW·无·5维 |
| Tin & Cassiterite | Tin | Tin | Cassiterite | Tin | 60–220 | 50 | OW·无·11维 |
| Dolomite | Dolomite | Wollastonite | Trona | Andradite | 150–200 | 40 | OW·无·3维 |
| Galena & Cryolite | Galena | Silver | Lead | Cryolite | 5–20 | 40 | 无·3维 |
| Garnierite & Nickel | Garnierite | Nickel | Cobaltite | Pentlandite | 10–40 | 40 | 无·11维 |
| Graphite & Diamond | Graphite | Graphite | Diamond | Coal | 5–20 | 40 | OW·无·11维 |
| Lazurite & Lapis | Lazurite | Sodalite | Lapis | Calcite | 20–50 | 40 | OW·无·8维 |
| Oilsands | Oilsands | Oilsands | Oilsands | Oilsands | 50–80 | 40 | OW·无·3维 |
| Saltpeter & Electrotine | Saltpeter | Diatomite | Electrotine | Alunite | 5–45 | 40 | 无·3维 |
| Soapstone | Soapstone | Talc | Glauconite | Pentlandite | 20–50 | 40 | OW·无·5维 |
| Beryllium | Beryllium | Beryllium | Emerald | Thorium | 5–30 | 30 | 无·12维 |
| Naquadah | Naquadah | Naquadah | Naquadah | Enriched Naquadah | 10–90 | 30 | 无·13维 |
| Grossular & Manganese | Grossular | Spessartine | Pyrolusite | Tantalite | 20–30 | 20 | OW·无·11维 |
| Kyanite & Mica | Kyanite | Mica | Cassiterite | Pollucite | 20–40 | 20 | OW·无·4维 |
| Quartzite | Quartzite | Barite | Certus Quartz | Certus Quartz | 80–120 | 20 | 无·2维 |
| Aqua, Ignis, & Amber | Aqua Infused Stone | Ignis Infused Stone | Amber | Cinnabar | 5–20 | 16 | 无·2维 |
| Perditio & Ordo | Perditio Infused Stone | Ordo Infused Stone | Amber | Cinnabar | 5–20 | 16 | 无·2维 |
| Terra & Aer | Terra Infused Stone | Aer Infused Stone | Amber | Cinnabar | 5–20 | 16 | 无·2维 |
| Scheelite & Tungstate | Scheelite | Scheelite | Tungstate | Lithium | 20–60 | 10 | 无·14维 |
| Sheldonite & Platinum | Sheldonite | Palladium | Platinum | Iridium | 40–50 | 5 | 无·4维 |
| Wulfenite & Molybdenum | Wulfenite | Molybdenite | Molybdenum | Powellite | 20–50 | 5 | 无·12维 |
| Bauxite | Bauxite | Ilmenite | Aluminium | Ilmenite | 10–80 | 80 | T1·13维 |
| Galena & Silver | Galena | Galena | Silver | Lead | 5–45 | 40 | T1·7维 |
| Bastnasite & Monazite | Bastnasite | Bastnasite | Monazite | Neodymium | 20–40 | 30 | T1·12维 |
| Quartzite & Quartz | Quartzite | Barite | Certus Quartz | Certus Quartz | 40–80 | 20 | T1·9维 |
| Ilmenite | Ilmenite | Chromite | Uvarovite | Perlite | 10–70 | 16 | T1·11维 |
| Arsenic | Arsenic | Bismuth | Antimony | Antimony | 40–60 | 60 | T2·7维 |
| Draconium | Draconium | Electrotine | Jade | Vinteum | 20–40 | 40 | T2·6维 |
| Oriharukon | Oriharukon | Tanzanite | Vyroxeres | Mirabilite | 30–60 | 40 | T2·3维 |
| Pitchblende | Pitchblende | Pitchblende | Uraninite | Uraninite | 30–60 | 40 | T2·11维 |
| Desh | Desh | Desh | Scheelite | Tungstate | 5–40 | 30 | T2·3维 |
| Uraninite & Uranium 238 | Uraninite | Uraninite | Uranium 238 | Uranium 238 | 20–30 | 20 | T2·11维 |
| Magnesite | Magnesite | Banded Iron | Sulfur | Opal | 55–65 | 110 | T3·3维 |
| Djurleite | Djurleite | Bornite | Wittichenite | Tetrahedrite | 40–70 | 80 | T3·1维 |
| Nitrogen | Nitrogen Ice | Ammonia Ice | Hydrogen Ice | Hydrogen Ice | 30–180 | 80 | T3·2维 |
| Oxygen | Oxygen Ice | Hydrogen Ice | Oxygen Ice | Hydrogen Ice | 30–180 | 80 | T3·2维 |
| Forsterite | Forsterite | Fayalite | Orange Descloizite | Red Descloizite | 20–90 | 50 | T3·1维 |
| Hedenbergite | Hedenbergite | Fayalite | Orange Descloizite | Red Descloizite | 20–90 | 50 | T3·1维 |
| Callisto Ice | Callisto Ice | Topaz | Blue Topaz | Alduorite | 40–60 | 40 | T3·3维 |
| Carbon Dioxide | Carbon Dioxide Ice | Oxygen Ice | Carbon | Carbon | 30–180 | 40 | T3·2维 |
| Fayalite | Fayalite | Green Fuchsite | Red Zircon | Red Fuchsite | 10–80 | 40 | T3·1维 |
| Methane | Methane Ice | Hydrogen Ice | Carbon | Carbon | 30–180 | 40 | T3·2维 |
| Bismuthinite | Bismuthinite | Stibnite | Bismuth | Bismutite | 5–80 | 30 | T3·1维 |
| Ledox | Ledox | Opal | Orichalcum | Rubracium | 55–65 | 30 | T3·3维 |
| Sulfur Dioxide | Sulfur Dioxide Ice | Oxygen Ice | Sulfur | Oxygen Ice | 30–180 | 20 | T3·2维 |
| Thorianite | Thorianite | Uraninite | Lepidolite | Spodumene | 30–60 | 17 | T3·1维 |
| Platinum & Palladium | Platinum | Chrome | Sheldonite | Palladium | 5–30 | 10 | T3·11维 |
| Chrome | Chrome | Tungstate | Molybdenum | Manganese | 5–15 | 5 | T3·3维 |
| Graphite | Graphite | Diamond | Coal | Graphite | 5–25 | 5 | T3·1维 |
| Uranium 238 & Plutonium 239 | Uranium 238 | Plutonium 239 | Thorium | Thorium | 5–40 | 5 | T3·4维 |
| Arsenopyrite | Arsenopyrite | Ferberite | Loellingite | Roquesite | 30–50 | 3 | T3·1维 |
| Olenite | Olenite | Fluor-Buergerite | Chromo-Alumino-Povondraite | Vanadio-Oxy-Dravite | 5–80 | 15 / 60 | T3·1维 |
| Ferberite | Ferberite | Huebnerite | Loellingite | Scheelite | 5–40 | 10 / 60 | T3·1维 |
| Mytryl | Mytryl | Jasper | Ceruclase | Vulcanite | 10–30 | 40 | T4·3维 |
| Gold & Infused Gold | Gold | Gold | Infused Gold | Platinum | 15–40 | 30 | T4·6维 |
| Quantium | Quantium | Amethyst | Rutile | Ardite | 5–25 | 30 | T4·3维 |
| Nickel & Iridium | Nickel | Iridium | Palladium | Mithril | 15–40 | 10 | T4·10维 |
| Pyrolusite | Pyrolusite | Apatite | Tantalite | Pyrochlore | 20–30 | 10 | T4·2维 |
| Rutile | Rutile | Titanium | Bauxite | Meteoric Iron | 5–20 | 8 | T4·3维 |
| Vanadium | Vanadium | Magnetite | Gold | Chrome | 10–50 | 60 | T5·6维 |
| Amethyst | Amethyst | Olivine | Prasiolite | Hedenbergite | 5–80 | 35 | T5·1维 |
| Galena & Sphalerite | Galena | Sphalerite | Fluorspar | Barite | 10–80 | 35 | T5·1维 |
| Tungsten | Tungsten | Raw Silicon | Deep Iron | Shadow Iron | 5–25 | 16 | T5·8维 |
| Nickel & Osmium | Nickel | Osmium | Iridium | Nickel | 5–30 | 10 | T5·10维 |
| Tiberium | Tiberium | Tiberium | Enriched Naquadah | Enriched Naquadah | 30–60 | 6 | T5·1维 |
| BArTiMaEuSNeK | BArTiMaEuSNeK | BArTiMaEuSNeK | BArTiMaEuSNeK | BArTiMaEuSNeK | 30–60 | 1 | T5·1维 |
| Niobium | Niobium | Yttrium | Gallium | Gallium | 5–30 | 60 | T6·4维 |
| Thorium | Thorium | Uranium 238 | Plutonium 241 | Uranium 235 | 10–30 | 60 | T6·6维 |
| Geikielite & Cryolite (F) | Geikielite | Cryolite (F) | Gadolinite (Ce) | Agardite (Nd) | 0–60 | 40 | T6·1维 |
| Agardite (Cd) | Agardite (Cd) | Agardite (La) | Demicheleite (Br) | Irarsite | 0–60 | 30 | T6·1维 |
| Agardite (Nd) | Agardite (Nd) | Agardite (Y) | Kashinite | Cerite | 0–60 | 30 | T6·1维 |
| Cerite & Nichromite | Cerite | Nichromite | Xenotime | Hibonite | 0–60 | 30 | T6·1维 |
| Cerite & Alburnite | Cerite | Alburnite | Miessiite | Hibonite | 22–58 | 20 | T6·1维 |
| Fluorite (F) | Fluorite (F) | Kashinite | Zircon | Cryolite (F) | 18–58 | 20 | T6·1维 |
| Geikielite & Yttrocerite | Geikielite | Yttrocerite | Lanthanite (La) | Barite (Ra) | 20–50 | 20 | T6·1维 |
| Hibonite | Hibonite | Yttrialite | Zirconolite | Cerite | 15–58 | 20 | T6·1维 |
| Honeaite | Honeaite | Miessiite | Samarskite (Y) | Samarskite (Yb) | 20–58 | 20 | T6·1维 |
| Lanthanite (Ce) | Lanthanite (Ce) | Fluorite (F) | Lafossaite | Florencite | 10–30 | 20 | T6·1维 |
| Titanite | Titanite | Zimbabweite | Zircon | Florencite | 0–40 | 20 | T6·1维 |
| Xenotime | Xenotime | Zirkelite | Crocoite | Irarsite | 0–40 | 20 | T6·1维 |
| Neutronium | Neutronium | Adamantium | Naquadah | Titanium | 5–30 | 10 | T6·11维 |
| Demicheleite (Br) | Demicheleite (Br) | Perroudite | Irarsite | Barite (Ra) | 10–20 | 8 | T6·1维 |
| Cryolite (F) | Cryolite (F) | Barite (Ra) | Honeaite | Florencite | 5–15 | 5 | T6·1维 |
| Fluorcaphite | Fluorcaphite | Lafossaite | Gadolinite (Ce) | Gadolinite (Y) | 5–25 | 5 | T6·1维 |
| Florencite | Florencite | Lautarite | Samarskite (Yb) | Polycrase | 10–35 | 4 | T6·1维 |
| Gadolinite (Ce) | Gadolinite (Ce) | Gadolinite (Y) | Agardite (La) | Agardite (Cd) | 15–40 | 4 | T6·1维 |
| Runite | Runite | Runite | Runite | Runite | 0–20 | 4 | T6·1维 |
| Yttrocerite | Yttrocerite | Lepersonnite | Lautarite | Fluorite (F) | 0–25 | 4 | T6·1维 |
| Iron | Iron | Iron | Iron | Iron | 20–40 | 1 | T6·1维 |
| Garnet Sand & Nether Star | Garnet Sand | Nether Star | Red Garnet | Yellow Garnet | 20–60 | 60 | T7·5维 |
| Black Plutonium | Black Plutonium | Red Garnet | Yellow Garnet | Borax | 5–25 | 40 | T7·6维 |
| Red Garnet | Red Garnet | Yellow Garnet | Chrysotile | Realgar | 10–30 | 40 | T7·4维 |
| Cadmium & Rare Earth | Cadmium | Caesium | Lanthanum | Cerium | 30–60 | 40 | T8·4维 |
| Samarium | Samarium | Neodymium | Tartarite | Tartarite | 10–40 | 10 | T8·3维 |
| Raw Tengam | Raw Tengam | Raw Tengam | Electrotine | Samarium | 30–180 | 80 | T9·1维 |
| Certus Quartz | Certus Quartz | Certus Quartz | Charged Certus Quartz | Quartz Sand | 40–80 | 60 | T9·2维 |
| Naquadah & Naquadria | Naquadah | Enriched Naquadah | Naquadria | Trinium | 10–90 | 40 | T9·1维 |
| Dilithium | Dilithium | Dilithium | Mysterious Crystal | Vinteum | 30–100 | 30 | T9·1维 |
| Draconium & Awakened Draconium | Draconium | Draconium | Awakened Draconium | Nether Star | 20–40 | 20 | T9·1维 |
| Neutronium & Cosmic Neutronium | Neutronium | Cosmic Neutronium | Black Plutonium | Bedrockium | 5–20 | 15 | T9·1维 |
| Neutronium & Infinity Catalyst | Neutronium | Adamantium | Infinity Catalyst | Bedrockium | 5–20 | 15 | T9·1维 |

## 二、主世界（Overworld）矿脉子集（21 条）

按高度范围升序排列；`密度`/`尺寸` 取自 GT5U 源码 `.density()` / `.size()`，可用于换算抽样密度与单脉方块量。

| 矿脉 | Primary | Secondary | Between | Sporadic | 高度 | 权重 | 密度 | 尺寸 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Graphite & Diamond | Graphite | Graphite | Diamond | Coal | 5–20 | 40 | 1 | 16 |
| Redstone | Redstone | Redstone | Ruby | Cinnabar | 5–40 | 60 | 2 | 24 |
| Chalcopyrite & Copper | Chalcopyrite | Iron | Pyrite | Copper | 5–60 | 80 | 3 | 24 |
| Brown Limonite & Iron | Brown Limonite | Yellow Limonite | Banded Iron | Malachite | 10–40 | 120 | 3 | 24 |
| Grossular & Manganese | Grossular | Spessartine | Pyrolusite | Tantalite | 20–30 | 20 | 2 | 16 |
| Kyanite & Mica | Kyanite | Mica | Cassiterite | Pollucite | 20–40 | 20 | 2 | 16 |
| Lazurite & Lapis | Lazurite | Sodalite | Lapis | Calcite | 20–50 | 40 | 4 | 16 |
| Soapstone | Soapstone | Talc | Glauconite | Pentlandite | 20–50 | 40 | 2 | 16 |
| Magnetite & Gold | Magnetite | Magnetite | Vanadium Magnetite | Gold | 30–60 | 160 | 2 | 32 |
| Coal | Coal | Coal | Coal | Lignite Coal | 30–80 | 80 | 5 | 32 |
| Apatite | Apatite | Apatite | Tricalcium Phosphate | Pyrochlore | 40–60 | 60 | 2 | 16 |
| Basaltic Mineral Sand | Basaltic Mineral Sand | Granitic Mineral Sand | Fullers Earth | Gypsum | 50–60 | 80 | 3 | 24 |
| Cassiterite Sand & Tin | Cassiterite Sand | Garnet Sand | Asbestos | Diatomite | 50–60 | 80 | 3 | 24 |
| Kaolinite | Kaolinite | Zeolite | Fullers Earth | Glauconite Sand | 50–70 | 60 | 4 | 16 |
| Rock Salt & Salt | Rock Salt | Salt | Lepidolite | Spodumene | 50–70 | 50 | 2 | 24 |
| Oilsands | Oilsands | Oilsands | Oilsands | Oilsands | 50–80 | 40 | 5 | 16 |
| Magnetite | Magnetite | Magnetite | Iron | Vanadium Magnetite | 60–180 | 160 | 2 | 32 |
| Tin & Cassiterite | Tin | Tin | Cassiterite | Tin | 60–220 | 50 | 4 | 24 |
| Chalcopyrite & Vermiculite | Chalcopyrite | Vermiculite | Cassiterite | Alunite | 80–200 | 80 | 3 | 24 |
| Lignite Coal | Lignite Coal | Lignite Coal | Lignite Coal | Coal | 80–210 | 160 | 7 | 32 |
| Dolomite | Dolomite | Wollastonite | Trona | Andradite | 150–200 | 40 | 4 | 24 |

## 三、矿石材料清单（去重，共 265 种）

`出现次数` = 在全部 118 条矿脉的 4 个槽位（Primary/Secondary/Between/Sporadic）中出现的总次数；`主世界出现` 为在 21 条主世界矿脉中的出现次数。

| 矿石材料 | 出现次数 | 主世界出现 |
| --- | --- | --- |
| Certus Quartz | 6 | — |
| Coal | 6 | 5 |
| Iron | 6 | 2 |
| Hydrogen Ice | 5 | — |
| Magnetite | 5 | 4 |
| Naquadah | 5 | — |
| Oxygen Ice | 5 | — |
| Uraninite | 5 | — |
| BArTiMaEuSNeK | 4 | — |
| Carbon | 4 | — |
| Cerite | 4 | — |
| Cinnabar | 4 | 1 |
| Enriched Naquadah | 4 | — |
| Florencite | 4 | — |
| Galena | 4 | — |
| Gold | 4 | 1 |
| Graphite | 4 | 2 |
| Lignite Coal | 4 | 4 |
| Nickel | 4 | — |
| Oilsands | 4 | 4 |
| Runite | 4 | — |
| Scheelite | 4 | — |
| Sulfur | 4 | — |
| Thorium | 4 | — |
| Uranium 238 | 4 | — |
| Amber | 3 | — |
| Apatite | 3 | 2 |
| Barite | 3 | — |
| Barite (Ra) | 3 | — |
| Cassiterite | 3 | 3 |
| Chrome | 3 | — |
| Cryolite (F) | 3 | — |
| Draconium | 3 | — |
| Electrotine | 3 | — |
| Fayalite | 3 | — |
| Fluorite (F) | 3 | — |
| Gadolinite (Ce) | 3 | — |
| Hibonite | 3 | — |
| Ilmenite | 3 | — |
| Irarsite | 3 | — |
| Iridium | 3 | — |
| Nether Quartz | 3 | — |
| Neutronium | 3 | — |
| Palladium | 3 | — |
| Platinum | 3 | — |
| Quartzite | 3 | — |
| Red Garnet | 3 | — |
| Tetrahedrite | 3 | — |
| Tin | 3 | 3 |
| Tungstate | 3 | — |
| Yellow Garnet | 3 | — |
| Adamantium | 2 | — |
| Agardite (Cd) | 2 | — |
| Agardite (La) | 2 | — |
| Agardite (Nd) | 2 | — |
| Alunite | 2 | 1 |
| Amethyst | 2 | — |
| Antimony | 2 | — |
| Banded Iron | 2 | 1 |
| Bastnasite | 2 | — |
| Bauxite | 2 | — |
| Bedrockium | 2 | — |
| Beryllium | 2 | — |
| Bismuth | 2 | — |
| Black Plutonium | 2 | — |
| Chalcopyrite | 2 | 2 |
| Copper | 2 | 1 |
| Demicheleite (Br) | 2 | — |
| Desh | 2 | — |
| Diamond | 2 | 1 |
| Diatomite | 2 | 1 |
| Dilithium | 2 | — |
| Ferberite | 2 | — |
| Fullers Earth | 2 | 2 |
| Gadolinite (Y) | 2 | — |
| Gallium | 2 | — |
| Garnet Sand | 2 | 1 |
| Geikielite | 2 | — |
| Glauconite | 2 | 1 |
| Hedenbergite | 2 | — |
| Honeaite | 2 | — |
| Kashinite | 2 | — |
| Lafossaite | 2 | — |
| Lautarite | 2 | — |
| Lead | 2 | — |
| Lepidolite | 2 | 1 |
| Loellingite | 2 | — |
| Magnesite | 2 | — |
| Miessiite | 2 | — |
| Molybdenum | 2 | — |
| Neodymium | 2 | — |
| Nether Star | 2 | — |
| Olivine | 2 | — |
| Opal | 2 | — |
| Orange Descloizite | 2 | — |
| Pentlandite | 2 | 1 |
| Pitchblende | 2 | — |
| Pyrite | 2 | 1 |
| Pyrochlore | 2 | 1 |
| Pyrolusite | 2 | 1 |
| Raw Tengam | 2 | — |
| Red Descloizite | 2 | — |
| Redstone | 2 | 2 |
| Rutile | 2 | — |
| Samarium | 2 | — |
| Samarskite (Yb) | 2 | — |
| Sheldonite | 2 | — |
| Silver | 2 | — |
| Sphalerite | 2 | — |
| Spodumene | 2 | 1 |
| Stibnite | 2 | — |
| Tantalite | 2 | 1 |
| Tartarite | 2 | — |
| Tiberium | 2 | — |
| Titanium | 2 | — |
| Vanadium Magnetite | 2 | 2 |
| Vinteum | 2 | — |
| Xenotime | 2 | — |
| Yttrocerite | 2 | — |
| Zircon | 2 | — |
| Aer Infused Stone | 1 | — |
| Agardite (Y) | 1 | — |
| Alburnite | 1 | — |
| Alduorite | 1 | — |
| Almandine | 1 | — |
| Aluminium | 1 | — |
| Ammonia Ice | 1 | — |
| Andradite | 1 | 1 |
| Aqua Infused Stone | 1 | — |
| Ardite | 1 | — |
| Arsenic | 1 | — |
| Arsenopyrite | 1 | — |
| Asbestos | 1 | 1 |
| Awakened Draconium | 1 | — |
| Basaltic Mineral Sand | 1 | 1 |
| Bentonite | 1 | — |
| Bismuthinite | 1 | — |
| Bismutite | 1 | — |
| Blue Topaz | 1 | — |
| Borax | 1 | — |
| Bornite | 1 | — |
| Brown Limonite | 1 | 1 |
| Cadmium | 1 | — |
| Caesium | 1 | — |
| Calcite | 1 | 1 |
| Callisto Ice | 1 | — |
| Carbon Dioxide Ice | 1 | — |
| Cassiterite Sand | 1 | 1 |
| Cerium | 1 | — |
| Ceruclase | 1 | — |
| Charged Certus Quartz | 1 | — |
| Chromite | 1 | — |
| Chromo-Alumino-Povondraite | 1 | — |
| Chrysotile | 1 | — |
| Cobaltite | 1 | — |
| Cosmic Neutronium | 1 | — |
| Crocoite | 1 | — |
| Cryolite | 1 | — |
| Deep Iron | 1 | — |
| Djurleite | 1 | — |
| Dolomite | 1 | 1 |
| Emerald | 1 | — |
| Fluor-Buergerite | 1 | — |
| Fluorcaphite | 1 | — |
| Fluorspar | 1 | — |
| Forsterite | 1 | — |
| Garnierite | 1 | — |
| Glauconite Sand | 1 | 1 |
| Granitic Mineral Sand | 1 | 1 |
| Green Fuchsite | 1 | — |
| Green Sapphire | 1 | — |
| Grossular | 1 | 1 |
| Gypsum | 1 | 1 |
| Huebnerite | 1 | — |
| Ignis Infused Stone | 1 | — |
| Infinity Catalyst | 1 | — |
| Infused Gold | 1 | — |
| Jade | 1 | — |
| Jasper | 1 | — |
| Kaolinite | 1 | 1 |
| Kyanite | 1 | 1 |
| Lanthanite (Ce) | 1 | — |
| Lanthanite (La) | 1 | — |
| Lanthanum | 1 | — |
| Lapis | 1 | 1 |
| Lazurite | 1 | 1 |
| Ledox | 1 | — |
| Lepersonnite | 1 | — |
| Lithium | 1 | — |
| Malachite | 1 | 1 |
| Manganese | 1 | — |
| Meteoric Iron | 1 | — |
| Methane Ice | 1 | — |
| Mica | 1 | 1 |
| Mirabilite | 1 | — |
| Mithril | 1 | — |
| Molybdenite | 1 | — |
| Monazite | 1 | — |
| Mysterious Crystal | 1 | — |
| Mytryl | 1 | — |
| Naquadria | 1 | — |
| Nichromite | 1 | — |
| Niobium | 1 | — |
| Nitrogen Ice | 1 | — |
| Olenite | 1 | — |
| Ordo Infused Stone | 1 | — |
| Orichalcum | 1 | — |
| Oriharukon | 1 | — |
| Osmium | 1 | — |
| Perditio Infused Stone | 1 | — |
| Perlite | 1 | — |
| Perroudite | 1 | — |
| Plutonium 239 | 1 | — |
| Plutonium 241 | 1 | — |
| Pollucite | 1 | 1 |
| Polycrase | 1 | — |
| Powellite | 1 | — |
| Prasiolite | 1 | — |
| Pyrope | 1 | — |
| Quantium | 1 | — |
| Quartz Sand | 1 | — |
| Raw Silicon | 1 | — |
| Realgar | 1 | — |
| Red Fuchsite | 1 | — |
| Red Zircon | 1 | — |
| Rock Salt | 1 | 1 |
| Roquesite | 1 | — |
| Rubracium | 1 | — |
| Ruby | 1 | 1 |
| Salt | 1 | 1 |
| Saltpeter | 1 | — |
| Samarskite (Y) | 1 | — |
| Sapphire | 1 | — |
| Shadow Iron | 1 | — |
| Soapstone | 1 | 1 |
| Sodalite | 1 | 1 |
| Spessartine | 1 | 1 |
| Sulfur Dioxide Ice | 1 | — |
| Talc | 1 | 1 |
| Tanzanite | 1 | — |
| Terra Infused Stone | 1 | — |
| Thorianite | 1 | — |
| Titanite | 1 | — |
| Topaz | 1 | — |
| Tricalcium Phosphate | 1 | 1 |
| Trinium | 1 | — |
| Trona | 1 | 1 |
| Tungsten | 1 | — |
| Uranium 235 | 1 | — |
| Uvarovite | 1 | — |
| Vanadio-Oxy-Dravite | 1 | — |
| Vanadium | 1 | — |
| Vermiculite | 1 | 1 |
| Vulcanite | 1 | — |
| Vyroxeres | 1 | — |
| Wittichenite | 1 | — |
| Wollastonite | 1 | 1 |
| Wulfenite | 1 | — |
| Yellow Limonite | 1 | 1 |
| Yttrialite | 1 | — |
| Yttrium | 1 | — |
| Zeolite | 1 | 1 |
| Zimbabweite | 1 | — |
| Zirconolite | 1 | — |
| Zirkelite | 1 | — |

## 附录：矿脉 → GT5U OreMix 枚举与完整维度

便于回溯校验：`枚举` 为 `OreMixes.java` 中的字段名，`维度` 为其 `.enableInDim(...)` 的全部取值。

| 矿脉 | OreMix 枚举 | 维度数 | 维度列表 |
| --- | --- | --- | --- |
| Lignite Coal | `LigniteCoal` | 2 | OW, BarnardC |
| Magnetite | `Magnetite` | 9 | OW, TWILIGHT_FOREST, BarnardE, Ceres, Deimos, Io, MakeMake, Seth, TcetiE |
| Magnetite & Gold | `Gold` | 14 | OW, THE_END, TWILIGHT_FOREST, Asteroids, BarnardF, Callisto, EndAsteroids, Mars, Phobos, Pluto, Seth, TcetiE, Triton, VegaB |
| Brown Limonite & Iron | `Iron` | 10 | OW, NETHER, TWILIGHT_FOREST, Callisto, Ceres, Ganymede, Mars, Mercury, Oberon, Pluto |
| Sulfur | `Sulfur` | 8 | NETHER, Anubis, CentauriBb, Deimos, Io, Mars, Phobos, Venus |
| Basaltic Mineral Sand | `MineralSand` | 5 | OW, Anubis, BarnardC, DimensionDef.Europa, Maahes |
| Cassiterite Sand & Tin | `GarnetTin` | 3 | OW, CentauriBb, DimensionDef.Europa |
| Chalcopyrite & Copper | `Copper` | 11 | OW, NETHER, THE_END, BarnardE, BarnardF, Callisto, Ceres, Enceladus, EndAsteroids, Moon, Proteus |
| Chalcopyrite & Vermiculite | `CopperTin` | 1 | OW |
| Coal | `Coal` | 2 | OW, TWILIGHT_FOREST |
| Nether Quartz | `NetherQuartz` | 3 | NETHER, CentauriBb, Neper |
| Tetrahedrite | `Tetrahedrite` | 12 | NETHER, THE_END, Asteroids, CentauriBb, Deimos, EndAsteroids, Ganymede, KuiperBelt, Mars, Miranda, VegaB, Venus |
| Almandine & Sapphire | `Sapphire` | 2 | TWILIGHT_FOREST, Horus |
| Apatite | `Apatite` | 3 | OW, TWILIGHT_FOREST, TcetiE |
| Bentonite & Olivine | `Olivine` | 8 | TWILIGHT_FOREST, Anubis, BarnardE, Ceres, EndAsteroids, Haumea, MakeMake, MehenBelt |
| Kaolinite | `KaoliniteZeolite` | 3 | OW, Neper, TcetiE |
| Redstone | `Redstone` | 10 | OW, NETHER, BarnardF, CentauriBb, Ganymede, Mars, Mercury, Miranda, VegaB, Venus |
| Rock Salt & Salt | `Salts` | 5 | OW, TWILIGHT_FOREST, BarnardC, Mars, TcetiE |
| Tin & Cassiterite | `Cassiterite` | 11 | OW, THE_END, TWILIGHT_FOREST, EndAsteroids, Io, MehenBelt, Miranda, Moon, Seth, TcetiE, Venus |
| Dolomite | `Dolomite` | 3 | OW, Anubis, Neper |
| Galena & Cryolite | `TFGalena` | 3 | TWILIGHT_FOREST, Anubis, Maahes |
| Garnierite & Nickel | `Nickel` | 11 | THE_END, TWILIGHT_FOREST, Deimos, EndAsteroids, KuiperBelt, Mars, MehenBelt, Phobos, Titan, Triton, Venus |
| Graphite & Diamond | `Diamond` | 11 | OW, TWILIGHT_FOREST, BarnardF, Ganymede, KuiperBelt, Mercury, Miranda, Phobos, Pluto, Proteus, Titan |
| Lazurite & Lapis | `Lapis` | 8 | OW, TWILIGHT_FOREST, Ceres, Deimos, Enceladus, EndAsteroids, MehenBelt, VegaB |
| Oilsands | `OilSand` | 3 | OW, BarnardC, TcetiE |
| Saltpeter & Electrotine | `SaltPeterElectrotine` | 3 | NETHER, CentauriBb, Ceres |
| Soapstone | `Soapstone` | 5 | OW, TWILIGHT_FOREST, Anubis, Ceres, Maahes |
| Beryllium | `Beryllium` | 12 | NETHER, THE_END, BarnardF, CentauriBb, Ceres, EndAsteroids, Haumea, MakeMake, Mars, Pluto, Titan, Venus |
| Naquadah | `Naquadah` | 13 | Asteroids, BarnardE, BarnardF, EndAsteroids, Haumea, KuiperBelt, Maahes, Mercury, Oberon, Pluto, Titan, VegaB, Venus |
| Grossular & Manganese | `Manganese` | 11 | OW, NETHER, BarnardE, BarnardF, CentauriBb, Ceres, EndAsteroids, Io, Oberon, Titan, Triton |
| Kyanite & Mica | `Mica` | 4 | OW, Anubis, BarnardC, Neper |
| Quartzite | `Quartz` | 2 | NETHER, Neper |
| Aqua, Ignis, & Amber | `AquaIgnis` | 2 | TWILIGHT_FOREST, Neper |
| Perditio & Ordo | `PerditioOrdo` | 2 | TWILIGHT_FOREST, Neper |
| Terra & Aer | `TerraAer` | 2 | TWILIGHT_FOREST, Neper |
| Scheelite & Tungstate | `Tungstate` | 14 | Asteroids, Callisto, Deimos, Enceladus, EndAsteroids, Ganymede, Haumea, KuiperBelt, MakeMake, Mars, Oberon, Pluto, Triton, VegaB |
| Sheldonite & Platinum | `Platinum` | 4 | Asteroids, EndAsteroids, Maahes, MehenBelt |
| Wulfenite & Molybdenum | `Molybdenum` | 12 | NETHER, THE_END, TWILIGHT_FOREST, BarnardE, Ceres, EndAsteroids, Mercury, Moon, Phobos, Pluto, Proteus, Titan |
| Bauxite | `Bauxite` | 13 | Asteroids, Ganymede, Haumea, KuiperBelt, MakeMake, Mercury, Moon, Phobos, Pluto, Proteus, Seth, TcetiE, Titan |
| Galena & Silver | `Galena` | 7 | Ganymede, Mars, Moon, Oberon, Triton, VegaB, Venus |
| Bastnasite & Monazite | `Monazite` | 12 | BarnardF, Callisto, Deimos, Enceladus, Haumea, Io, MakeMake, Moon, Seth, Titan, Triton, Venus |
| Quartzite & Quartz | `QuartzSpace` | 9 | CentauriBb, Horus, Io, Mars, Moon, Phobos, Proteus, TcetiE, Venus |
| Ilmenite | `TitaniumChrome` | 11 | Asteroids, Callisto, Ganymede, MehenBelt, Mercury, Miranda, Moon, Pluto, Proteus, TcetiE, Titan |
| Arsenic | `HeavyPentele` | 7 | BarnardC, Mars, Mercury, Neper, Phobos, Titan, VegaB |
| Draconium | `Draconium` | 6 | Deimos, Horus, Mercury, Miranda, Phobos, Seth |
| Oriharukon | `Oriharukon` | 3 | Deimos, Horus, Phobos |
| Pitchblende | `Pitchblende` | 11 | BarnardF, CentauriBb, Haumea, Io, KuiperBelt, MakeMake, Mars, Oberon, Phobos, VegaB, Venus |
| Desh | `Desh` | 3 | Anubis, Mars, Miranda |
| Uraninite & Uranium 238 | `Uranium` | 11 | BarnardE, Ceres, Deimos, Enceladus, Ganymede, Haumea, KuiperBelt, MakeMake, MehenBelt, Phobos, Proteus |
| Magnesite | `Europa` | 3 | DimensionDef.Europa, Horus, TcetiE |
| Djurleite | `CopperSulfits` | 1 | ROSS128B |
| Nitrogen | `NitrogenIce` | 2 | ASTEROIDS, KUIPERBELT |
| Oxygen | `HHOIce` | 2 | ASTEROIDS, KUIPERBELT |
| Forsterite | `Forsterit` | 1 | ROSS128B |
| Hedenbergite | `Hedenbergit` | 1 | ROSS128B |
| Callisto Ice | `CallistoIce` | 3 | Anubis, Callisto, Maahes |
| Carbon Dioxide | `CarbonIce` | 2 | ASTEROIDS, KUIPERBELT |
| Fayalite | `RedZircon` | 1 | ROSS128B |
| Methane | `HydrocarbonIce` | 2 | ASTEROIDS, KUIPERBELT |
| Bismuthinite | `Bismuth` | 1 | ROSS128B |
| Ledox | `Ledox` | 3 | DimensionDef.Europa, Enceladus, Horus |
| Sulfur Dioxide | `SulfurIce` | 2 | ASTEROIDS, KUIPERBELT |
| Thorianite | `Thorianit` | 1 | ROSS128B |
| Platinum & Palladium | `PlatinumChrome` | 11 | Asteroids, Callisto, Ceres, Ganymede, Io, KuiperBelt, MehenBelt, Mercury, Oberon, Pluto, Seth |
| Chrome | `EuropaCore` | 3 | DimensionDef.Europa, Maahes, TcetiE |
| Graphite | `RossCarbon` | 1 | ROSS128B |
| Uranium 238 & Plutonium 239 | `RichNuclear` | 4 | Callisto, Ceres, Ganymede, Io |
| Arsenopyrite | `Roquesit` | 1 | ROSS128B |
| Olenite | `TurmalinAlkali` | 1 | ROSS128B |
| Ferberite | `RossTungstate` | 1 | ROSS128B |
| Mytryl | `Mytryl` | 3 | Anubis, Horus, Io |
| Gold & Infused Gold | `InfusedGold` | 6 | BarnardE, Haumea, Io, Proteus, Titan, VegaB |
| Quantium | `Quantium` | 3 | Horus, Maahes, Venus |
| Nickel & Iridium | `IridiumMytryl` | 10 | Enceladus, Io, KuiperBelt, MehenBelt, Mercury, Miranda, Seth, Titan, Triton, Venus |
| Pyrolusite | `LuVTantalite` | 2 | Io, Miranda |
| Rutile | `Rutile` | 3 | Anubis, Titan, Venus |
| Vanadium | `VanadiumGold` | 6 | BarnardF, Enceladus, Maahes, MakeMake, Proteus, VegaB |
| Amethyst | `Ross128baAmethyst` | 1 | ROSS128BA |
| Galena & Sphalerite | `Fluorspar` | 1 | ROSS128BA |
| Tungsten | `TungstenIrons` | 8 | BarnardC, BarnardE, BarnardF, Neper, Oberon, Pluto, Proteus, Triton |
| Nickel & Osmium | `Osmium` | 10 | BarnardC, Enceladus, KuiperBelt, MehenBelt, Miranda, Oberon, Pluto, Proteus, Seth, Titan |
| Tiberium | `Tiberium` | 1 | ROSS128BA |
| BArTiMaEuSNeK | `Bart` | 1 | ROSS128BA |
| Niobium | `Niobium` | 4 | BarnardF, MakeMake, Triton, VegaB |
| Thorium | `UraniumGTNH` | 6 | BarnardE, BarnardF, Haumea, Pluto, Triton, VegaB |
| Geikielite & Cryolite (F) | `GTPP4` | 1 | EVERGLADES |
| Agardite (Cd) | `GTPP1` | 1 | EVERGLADES |
| Agardite (Nd) | `GTPP2` | 1 | EVERGLADES |
| Cerite & Nichromite | `GTPP3` | 1 | EVERGLADES |
| Cerite & Alburnite | `GTPP12` | 1 | EVERGLADES |
| Fluorite (F) | `GTPP11` | 1 | EVERGLADES |
| Geikielite & Yttrocerite | `GTPP10` | 1 | EVERGLADES |
| Hibonite | `GTPP5` | 1 | EVERGLADES |
| Honeaite | `GTPP7` | 1 | EVERGLADES |
| Lanthanite (Ce) | `GTPP9` | 1 | EVERGLADES |
| Titanite | `GTPP8` | 1 | EVERGLADES |
| Xenotime | `GTPP6` | 1 | EVERGLADES |
| Neutronium | `Neutronium` | 11 | BarnardE, BarnardF, Haumea, KuiperBelt, Maahes, MakeMake, MehenBelt, Pluto, Proteus, Triton, VegaB |
| Demicheleite (Br) | `GTPP14` | 1 | EVERGLADES |
| Cryolite (F) | `GTPP13` | 1 | EVERGLADES |
| Fluorcaphite | `GTPP15` | 1 | EVERGLADES |
| Florencite | `GTPP17` | 1 | EVERGLADES |
| Gadolinite (Ce) | `GTPP18` | 1 | EVERGLADES |
| Runite | `GTPP19` | 1 | EVERGLADES |
| Yttrocerite | `GTPP16` | 1 | EVERGLADES |
| Iron | `GTPP0` | 1 | EVERGLADES |
| Garnet Sand & Nether Star | `NetherStar` | 5 | BarnardE, Haumea, Horus, TcetiE, VegaB |
| Black Plutonium | `BlackPlutonium` | 6 | BarnardC, CentauriBb, Horus, MakeMake, Pluto, TcetiE |
| Red Garnet | `Garnet` | 4 | BarnardF, Horus, MakeMake, VegaB |
| Cadmium & Rare Earth | `RareEarth` | 4 | BarnardE, BarnardF, CentauriBb, VegaB |
| Samarium | `SecondLanthanid` | 3 | BarnardC, CentauriBb, Seth |
| Raw Tengam | `Tengam` | 1 | Seth |
| Certus Quartz | `CertusQuartz` | 2 | Horus, Neper |
| Naquadah & Naquadria | `Naquadria` | 1 | Maahes |
| Dilithium | `Dilithium` | 1 | Neper |
| Draconium & Awakened Draconium | `AwakenedDraconium` | 1 | MehenBelt |
| Neutronium & Cosmic Neutronium | `CosmicNeutronium` | 1 | Horus |
| Neutronium & Infinity Catalyst | `InfinityCatalyst` | 1 | Anubis |


## 本作实际采用（清单第 4 项）

用户选择「只换矿种名，保留现有矿脉结构」：本作的 12 个矿种槽位（`WorldGen::OreType`）名称取自本表，
但矿脉仍是「一条主矿 + 一条伴生」的既有结构，不引入 GTNH 的 Primary/Secondary/Between/Sporadic 四层配比。
**枚举数值顺序不变**，所以矿脉分布、演示脚点与 `world.*` 校验和都与改名前一致。

| 槽位 | 本作矿种 | 物品 id | GTNH 来源 | 游戏内用途 |
|---|---|---|---|---|
| 0 | 磁铁矿 Magnetite | `magnetite_ore` | Magnetite / Magnetite & Gold（30–60、60–180，权重 160） | 铁锭（主） |
| 1 | 黄铜矿 Chalcopyrite | `chalcopyrite_ore` | Chalcopyrite & Copper（5–60）、Chalcopyrite & Vermiculite（80–200） | 铜锭 |
| 2 | 煤 Coal | `coal` | Coal（30–80）、Lignite Coal（80–210） | 燃料 / 钢 |
| 3 | 石料 Stone | `stone` | 非 GTNH 矿种（基础岩石） | 石砖 |
| 4 | 油砂 Oilsands | `oilsands` | Oilsands（50–80） | 暂无配方（石油化工留 1.0） |
| 5 | 独居石 Monazite | `monazite_ore` | 稀土矿（GTNH 主世界不含，取自稀土/钍族） | 稀有晶体 |
| 6 | 褐铁矿 Brown Limonite | `limonite_ore` | Brown Limonite & Iron（10–40，权重 120） | 铁锭（同族第二条路线 `limonite_ingot`） |
| 7 | 天然气 Natural Gas | `natural_gas` | GTNH 流体矿脉 | 暂无配方 |
| 8 | 硫磺 Sulfur | `sulfur` | GTNH 硫磺矿脉（下界） | 暂无配方 |
| 9 | 铝土矿 Bauxite | `bauxite` | GTNH 铝土矿 | 暂无配方 |
| 10 | 锂辉石 Spodumene | `spodumene_ore` | Rock Salt & Salt 的 Between 槽位（50–70） | 暂无配方 |
| 11 | 沥青铀矿 Pitchblende | `pitchblende_ore` | GTNH 铀源 | 暂无配方 |

伴生（`CompanionByOre`，按本表的 Secondary/Sporadic 槽位 + 矿床学常识）：
磁铁矿→褐铁矿、黄铜矿→硫磺、煤→石料、石料→磁铁矿、油砂→天然气、独居石→沥青铀矿、
褐铁矿→磁铁矿、天然气→油砂、硫磺→黄铜矿、铝土矿→磁铁矿、锂辉石→独居石、沥青铀矿→独居石。

未采用的 GTNH 主世界矿脉（本作没有对应产物，留给后续扩展）：Redstone、Graphite & Diamond、Lazurite & Lapis、
Soapstone、Grossular & Manganese、Kyanite & Mica、Apatite、Basaltic/Granitic Mineral Sand、Cassiterite（锡）、
Kaolinite、Rock Salt & Salt、Dolomite、Chalcopyrite & Vermiculite 的蛭石、Tin & Cassiterite。
