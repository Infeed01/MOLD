# MOLD (nome provvisorio)

Virtual instrument di INFEED: ascolta il mix dal sidechain e cresce, come una muffa, solo nelle bande e nei momenti rimasti liberi. Tu suoni le note e gli accordi; dove e quando suonare lo decide il mix.

Stato: **0.1.0, prima build** - motore completo secondo la specifica v1, interfaccia provvisoria.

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

## Scelte prese nella 0.1.0 (da confermare)
- Accordi: un solo "cervello" con tre voci (bassa, media, alta) che si dividono RANGE in tre registri.
- BLEND: a sinistra solo A, a destra solo B, a meta A sta sotto e B sopra.
- DECAY / BRIGHT / DIRT separati per A e B.
- Ogni nota aspetta 6 ms prima di suonare: se intanto arriva la cassa, non nasce.
- Niente preset e niente SEED per ora.
