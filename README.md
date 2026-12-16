# MOLD (nome provvisorio)

Virtual instrument di INFEED: ascolta il mix dal sidechain e cresce, come una muffa, solo nelle bande e nei momenti rimasti liberi. Tu suoni le note e gli accordi; dove e quando suonare lo decide il mix.

Stato: **0.2.0** - motore completo secondo la specifica v1, interruttore sugli accordi, SEED che muta i materiali, 30 preset divisi per uso, interfaccia nello stile degli altri plugin INFEED con il contorno della muffa animato.

- `Source/MoldEngine.h` - il motore (senza JUCE): analisi a 30 bande senza latenza, SPACE ABS/REL, colonizzazione (GROWTH / RETREAT), FREEZE, MEMORY, forme SWARM e VOICES, cinque materiali (METAL, ORGANIC, GLASS, SCREECH, HOWL), effetti CORRODE, ECHO, SPORE che vivono solo nello spazio libero.
- `Source/PluginProcessor.*` - il plugin JUCE 8.0.10 (VST3 e AU), con ingresso sidechain come KICK LOCK di CRUCIBLE.
- `ui/index.html` - l'interfaccia (pagina web dentro il plugin): la mappa in cui il mix scorre in grigio e la muffa cresce a colori nei buchi.
- `tests/engine_test.cpp` - test automatici del motore.
- `tools/render_cli.cpp` - prova offline: loop di prova nel sidechain, scrive i WAV.

Ogni push su `main` compila per Mac e mette installer e zip nel ramo `bin`.

## Uso in Ableton
1. Metti MOLD su una traccia MIDI e tieni un accordo.
2. Nel menu sidechain dello strumento scegli la traccia (o il gruppo) da ascoltare.
3. HUNGER decide quanto spazio si prende. In una traccia piena usa SPACE su REL.

## Novita della 0.2.2
- **Spazio libero misurato banda per banda dentro la sua escursione** (tetto e pavimento recenti), non piu a un livello fisso. Prima con una cassa hardtechno vera suonava solo con HUNGER al massimo e su un mix pieno restava muto. Adesso HUNGER a meta suona sia sulla cassa (ABS) sia sul mix pieno (REL), il risultato non dipende dal volume del sidechain e un rumore fermo resta occupato.
- Test nuovi in `tests/engine_test.cpp`: cassa distorta a 170 BPM, mix pieno a 170 BPM, rumore fermo, stesso mix 12 dB piu basso.
- Per compilare sul Mac senza GitHub: `bash "$HOME/Desktop/INFEED PLUGINS/MOLD/build-mold.sh"` (prende il ramo `mac-local`, installa in ~/Library/Audio/Plug-Ins).

## Novita della 0.2.0
- **CHORD:** ONE BRAIN (tre voci che si dividono l'accordo, piu pulito su una traccia piena) oppure PER NOTE (una colonia per ogni nota tenuta, piu denso, per un sidechain spoglio come il gruppo delle drums).
- **SEED:** ogni materiale ha sei "geni" interni (parziali, FM, vibrato, come sale lo stridore...). SEED li muta e sceglie anche i materiali, MUTATE fa un passo piccolo, KEEP e TRASH insegnano i gusti (file INFEED/MOLD/taste.json), ORIGINAL torna ai materiali di serie. SEED non tocca RANGE, SPACE, HUNGER, forma ed effetti.
- **Preset:** 30 di fabbrica in tre categorie per uso (DRUMS, FULL MIX, BREAK) in `presets/factory.txt`, generati da `tools/make_presets.py`; quelli dell'utente in INFEED/MOLD/Presets. I preset non toccano OUTPUT.
- **Grafica:** pannelli, manopole e logo della famiglia INFEED (manopola e fondo virati al verde). L'artwork animato e il contorno della muffa che esce dalla mappa: avanza con HUNGER e con lo spazio libero, si ritira di scatto quando entra la cassa.
- `tests/preset_test.cpp` - ogni preset passa dal motore e deve suonare nei limiti.
