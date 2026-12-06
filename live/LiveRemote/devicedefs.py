# devicedefs: what the device page offers beyond a device's own parameters, as data (devicekit.py builds it).
#
# Per device class (Live's class_name):
#   options     the buttons above the parameters, in order:
#                 ("toggle", label, parameter)          on / off of a device parameter (by name; "@name": by the
#                                                       parameter's original name)
#                 ("switch", label, parameter, labels)  steps through a list parameter, its choices named by labels
#                                                       (parameter: a device parameter or one of the page's own below)
#                 ("trigger", label, action)            a one-shot action (devicekit.ACTIONS); "?action" only active
#                                                       while the action is available
#   params      parameters of the page's own that the banks name, after the device's:
#                 ("choice", name, values, default)     a list kept by the page (banks switch their slots on it)
#                 ("list", name, list property, index property)          a device property pair as a list
#                 ("model", original, name, list property, index property)  the same, found by the banks under
#                                                       its original name
#                 ("int", original, name, property, low, high, unit)    an integer device property
#               (original None: found by name; a property ending in "~": <property>_index where the device has it)
#                 ("fixed", original, name, values, default, property)  a list of fixed values over a device property
#                 ("flag", name, property[, labels])    a boolean device property (shown as labels: off, on)
#                 ("routing_type" | "routing_channel", name, routing property)  a device routing's type / channel
#   enable      (parameter, controlling parameter, "==n" | "!=n"): the parameter is enabled only while the
#               controlling one's value is / is not n
#   sidechain   the device parameter that switches its sidechain on: the input routing as three list parameters
#               (where Live's API gives the device an input routing)
#   graphic     where the device's graphic sits on the page and what it is told:
#                 regions   [(kind, keys, {bank: (first column, last column)})]: kind "lr" sends <keys[0]> / <keys[1]>
#                           as the left / right x of those columns, "sw" start and width (and keys[2]: visible)
#                 focus     {view key: matcher}: true while a touched parameter's shown name matches
#                           ("=Name" exact, "^Prefix" starts with, "~regex" matches; a list: any of them)
#                 state     {view key: page parameter}: that parameter's value
#                 envelope  (prefixes, {view key: prefixes}): which envelope parts the bank shows / touches
#                 every bank: regions with "every" in place of the banks (columns 3-5), shrink_columns override
#                 width_to  "button": a start / width region ends at the column's button edge
#                 raw_names focus rules test the parameters' own names, not the bank's display names
#                 redraw_on parameters whose change redraws the graphic; selection: the touched column is the
#                           device's selected parameter (Add to Matrix)
#                 live_component  Live's own component for the class stays (focus_fn: its focus from these rules)
#                 generic / max_device / autoshift: the plain page, a Max device's page, Auto Shift's visor
#                 shrink    "all": every column shows small values while the graphic is shown
#                 always    the graphic is shown on every bank
#   base        "live": Live's own decorator / component for the class stay and these entries are added to them

DEVICES = {
    # ---- dynamics and filters with a sidechain ----
    "AutoFilter2": dict(
        options=[("switch", "Stereo Mode", "LFO Stereo Mode", ["Phase", "Spin"]),
                 ("switch", "LFO Q Mode", "LFO Q Mode", ["None", "Steps", "S&H"]),
                 ("switch", "Filter Slope", "Filter Slope", ["12", "24"]),
                 ("switch", "Morph Slope", "Morph Slope", ["6", "12", "24", "48"]),
                 ("toggle", "Env S&H On", "Env S&H On"), ("toggle", "Env Hold On", "Env Hold On"),
                 ("toggle", "S/C EQ On", "S/C EQ On"), ("toggle", "External", "S/C On"),
                 ("toggle", "Listen", "Side Chain Listen"), ("toggle", "Clip", "Soft Clip On")],
        sidechain="S/C On",
        graphic=dict(regions=[("lr", ("FilterLeft", "FilterRight"), {0: (1, 4), 1: (1, 4), 2: (1, 4)})],
                     focus={"FilterFocus": ["=Frequency", "=Resonance"]})),
    "Compressor2": dict(
        base="live",
        options_replace=[("toggle", "Auto Release", "Auto Release On/Off"), ("toggle", "Makeup", "Makeup"),
                         ("toggle", "Listen", "S/C Listen"), ("toggle", "External", "S/C On"),
                         ("toggle", "S/C EQ On", "S/C EQ On")],
        graphic=dict(regions=[("sw", ("VisualisationLeft", "VisualisationWidth"), {0: (0, 3)})],
                     focus={"AdjustingThreshold": "=Threshold"}, width_to="button", redraw_on="S/C On")),
    "Gate": dict(
        options=[("switch", "Flip", "FlipMode", ["Normal", "Flip"]), ("toggle", "S/C EQ On", "S/C EQ On"),
                 ("toggle", "External", "S/C On"), ("toggle", "Listen", "S/C Listen")],
        sidechain="S/C On", graphic=dict(redraw_on="S/C On")),
    "GlueCompressor": dict(
        options=[("toggle", "Clip On", "Peak Clip In"), ("toggle", "S/C EQ On", "S/C EQ On"),
                 ("toggle", "External", "S/C On"), ("toggle", "Listen", "Sidechain Listen")],
        sidechain="S/C On", graphic=dict(redraw_on="S/C On")),
    "MultibandDynamics": dict(
        options=[("toggle", "External", "S/C On"), ("toggle", "Listen", "Sidechain Listen"),
                 ("toggle", "Low On", "Band Activator (Low)"), ("toggle", "Mid On", "Band Activator (Mid)"),
                 ("toggle", "High On", "Band Activator (High)"), ("toggle", "Soft Knee", "Soft Knee On/Off"),
                 ("switch", "Mode", "Peak/RMS Mode", ["Peak", "RMS"])],
        params=[("choice", "Band Select", ["Low", "Mid", "High"], 0)],
        sidechain="S/C On", graphic=dict(redraw_on="S/C On")),

    # ---- other audio effects ----
    "AutoPan2": dict(
        options=[("switch", "LFO Stereo Mode", "LFO Stereo Mode", ["Phase", "Spin"]),
                 ("toggle", "LFO Invert", "LFO Invert"), ("toggle", "Harmonic", "Harmonic"),
                 ("toggle", "Vintage", "Vintage")],
        graphic=dict(regions=[("lr", ("VisualizationLeft", "VisualizationRight"), {0: (3, 5), 1: (3, 5)})],
                     focus={"LfoFocus": ["=LFO Amount", "=LFO Freq", "=LFO Time", "=LFO Synced", "=LFO 16th",
                                         "=LFO Phase", "=LFO Offset", "=LFO Spin", "=LFO Morph", "=Tremolo Morph",
                                         "=LFO Attack"]})),
    "Erosion2": dict(
        graphic=dict(regions=[("lr", ("VisualizationLeft", "VisualizationRight"), "every")], shrink_columns=(3, 4))),
    "Saturator": dict(
        graphic=dict(regions=[("lr", ("ShaperLeft", "ShaperRight"), {0: (2, 4), 1: (2, 4)}),
                              ("lr", ("SpectrumFilterLeft", "SpectrumFilterRight"), {2: (2, 5)})],
                     focus={"AdjustingShaper": "~^(Drive|Threshold|WS)", "AdjustingFilter": "~^Color"},
                     raw_names=True)),
    "Limiter": dict(
        options=[("switch", "Routing", "Routing", ["L/R", "M/S"]), ("toggle", "Auto Release", "Auto"),
                 ("toggle", "Maximize", "Maximize On")]),
    "Roar": dict(
        params=[("choice", "Stage Select", ["1", "2", "3"], 0), ("list", "Routing", "routing_mode_list", "routing_mode_index"),
                ("choice", "Source", ["LFO 1", "LFO 2", "Env", "Noise"], 0)],
        options=[("toggle", "MIDI > FB Note", "Feedback Note Source"), ("toggle", "Input Listen", "Envelope Listen"),
                 ("toggle", "Comp Hp", "Comp Hp On"), ("toggle", "Color", "Color On"),
                 ("toggle", "Shaper 1", "Shaper 1 On"), ("toggle", "Shaper 2", "Shaper 2 On"),
                 ("toggle", "Shaper 3", "Shaper 3 On"), ("toggle", "Stage 1", "Stage 1 On"),
                 ("toggle", "Stage 2", "Stage 2 On"), ("toggle", "Stage 3", "Stage 3 On"),
                 ("toggle", "Filter 1", "Flt 1 On"), ("toggle", "Filter 2", "Flt 2 On"), ("toggle", "Filter 3", "Flt 3 On"),
                 ("toggle", "Filter 1 Pre", "Flt 1 Pre On"), ("toggle", "Filter 2 Pre", "Flt 2 Pre On"),
                 ("toggle", "Filter 3 Pre", "Flt 3 Pre On"), ("toggle", "FB Invert", "FB Invert"),
                 ("toggle", "Fb Gate", "Fb Gate On"), ("toggle", "Env Hold On", "Env Hold On"),
                 ("toggle", "External", "S/C On"),
                 ("trigger", "Add to Matrix", "?add_to_matrix"),
                 ("trigger", "Go to Lfo 1", "source:Source:0:Mod Sources"),
                 ("trigger", "Go to Lfo 2", "source:Source:1:Mod Sources"),
                 ("trigger", "Go to Env", "source:Source:2:Mod Sources"),
                 ("trigger", "Go to Noise", "source:Source:3:Mod Sources"),
                 ("trigger", "Reset Matrix", "?reset_matrix")],
        sidechain_props=(("audio_sidechain_routing", "S/C On", False), ("midi_sidechain_routing", "Feedback Note Source", True)),
        graphic=dict(regions=[("lr", ("ShaperLeft", "ShaperRight"), {0: (1, 3), 2: (2, 4)}),
                              ("lr", ("FilterLeft", "FilterRight"), {2: (5, 7)}),
                              ("lr", ("ModulationSourceLeft", "ModulationSourceRight"), {3: (1, 4)})],
                     state={"ActiveStageIndex": "Stage Select", "ModulationSourceIndex": "Source"},
                     focus={"AdjustingShaper": "~^Shaper (1|2|3) (Type|Amt)", "AdjustingBias": "~^Shaper (1|2|3) Bias",
                            "AdjustingFilter": "^Flt", "AdjustingModulationSource": "~^(LFO 1|LFO 2|Env|Noise)"},
                     redraw_on=("S/C On", "Feedback Note Source"), selection=True)),
    "Delay": dict(
        params=[("choice", "Channel", ["Left", "Right"], 0)],
        options=[("switch", "Smoothing", "Smoothing", ["Repitch", "Fade", "Jump"]), ("toggle", "Filter", "Filter On"),
                 ("toggle", "Link Channels", "Link"), ("toggle", "L Sync", "L Sync"), ("toggle", "R Sync", "R Sync"),
                 ("toggle", "Freeze", "Freeze"), ("toggle", "Ping Pong", "Ping Pong")],
        graphic=dict(regions=[("sw", ("VisualisationStart", "VisualisationWidth", "IsVisualisationVisible"),
                               {0: (3, 5), 2: (0, 1)})],
                     focus={"AdjustingFilter": "^Filter"})),
    "Chorus2": dict(
        options=[("toggle", "FB Invert", "FB Invert"), ("toggle", "High Pass", "HP On"),
                 ("switch", "Delay Taps", "Delay Taps", ["1 Tap", "2 Taps"])],
        graphic=dict(regions=[("lr", ("LfoLeft", "LfoRight"), {0: (1, 4)})],
                     focus={"AdjustingLfo": ["=Rate", "=Amount", "=Shaping"], "AdjustingLfoPhase": "=Offset"})),
    "Echo": dict(base="live", graphic=dict(live_component=True, focus_fn="echo")),
    "Eq8": dict(
        eq8=True,
        graphic=dict(always=True, shrink="all",
                     focus={"AdjustingSelectedBand": "~([1-8] [A-z ]+ [A])|(Scale)", "ChangingSelectedBand": "=Band"},
                     raw_names=True)),
    "Shifter": dict(
        options_replace=[("toggle", "Delay", "Delay On"), ("toggle", "Delay Sync", "Delay Sync"),
                         ("toggle", "Sync", "LFO Sync"), ("toggle", "Stereo Mode", "LFO Stereo Mode"),
                         ("toggle", "Wide", "Wide"), ("toggle", "RM Drive", "RM Drive"),
                         ("toggle", "Env. Follow", "Env On")],
        params=[("model", "Global_PitchMode", "Pitch Mode", "pitch_mode_list", "pitch_mode_index"),
                ("int", "MidiPitch_PitchBendRange", "Pitch Bend Range", "pitch_bend_range", 0, 24, " st")],
        enable=[("Pitch Bend Range", "Pitch Mode", "==1")],
        graphic=dict(live_component=True)),
    "Spectral": dict(
        base="live",
        options=[("switch", "Order", "Order", ["Frz > Dly", "Dly > Frz"]),
                 ("switch", "Spectral Res.", "Spectral Resolution", ["Lo", "Mid", "Hi", "Ultra"]),
                 ("toggle", "0 Lcy. Dry", "Zero Latency Dry"), ("toggle", "Avoid Onset", "Avoid Freezing Onsets")]),
    "Transmute": dict(
        params=[("list", "Frequency Dial Mode", "frequency_dial_mode_list", "frequency_dial_mode~"),
                ("list", "Midi Gate", "midi_gate_list", "midi_gate~"), ("list", "Mod Mode", "mod_mode_list", "mod_mode~"),
                ("list", "Mono Poly", "mono_poly_list", "mono_poly~"), ("list", "Pitch Mode", "pitch_mode_list", "pitch_mode~"),
                ("int", None, "Pitch Bend Range", "pitch_bend_range", 0, 24, " st"),
                ("fixed", None, "Polyphony", ["2", "4", "8", "16"], 0, "polyphony~"),
                ("flag", "Is Effectively Following Scale", "is_effectively_following_scale")],
        options=[("toggle", "Use Scale", "Use Scale"), ("toggle", "Quantize", "Quantize"),
                 ("switch", "frequency_dial_mode_opt", "Frequency Dial Mode", ["Hz", "Note"])]),
    "Resonator": dict(
        base="live", options=[("toggle", "Use Scale", "Use Current Scale")],
        params=[("flag", "Is Effectively Following Scale", "is_effectively_following_scale")]),
    "Hybrid": dict(graphic=dict(live_component=True)),
    "Tuner": dict(
        params=[("flag", "Frequency", "display_pitch_in_hz", ["Cents", "Hertz"])],
        graphic=dict(shrink="all")),
    "AutoShift": dict(
        params=[("list", "Input Range", "input_range_list", "input_range"),
                ("list", "Mono Poly", "mono_poly_list", "mono_poly"),
                ("list", "Poly Voice Count", "poly_voice_count_list", "poly_voice_count")],
        options=[("toggle", "MIDI In", "!midi_enabled"),
                 ("toggle", "Quantizer", "Quantizer On", "not midi"), ("toggle", "Smooth", "Smooth On", "not midi"),
                 ("toggle", "LFO", "LFO On"), ("toggle", "LFO Sync", "LFO Sync"),
                 ("toggle", "Latch", "Latch", "midi"), ("toggle", "Live Mode", "!live_mode"),
                 ("toggle", "Retrigger", "LFO Retrig On"), ("toggle", "Use Scale", "Scale Aware", "not midi"),
                 ("switch", "Mono Poly", "Mono Poly", ["Mono", "Poly"], "midi")],
        graphic=dict(autoshift=True)),

    # ---- instruments ----
    "Drift": dict(
        params=[("choice", "Osc Select", ["Osc 1", "Osc 2"], 0), ("choice", "Mod Slot", ["1", "2", "3"], 0),
                ("choice", "Mod Dest", ["Shape", "Pitch", "Filter", "LFO"], 0),
                ("list", "Mod Source 1", "mod_matrix_source_1_list", "mod_matrix_source_1_index"),
                ("list", "Mod Source 2", "mod_matrix_source_2_list", "mod_matrix_source_2_index"),
                ("list", "Mod Source 3", "mod_matrix_source_3_list", "mod_matrix_source_3_index"),
                ("model", "Oscillator1_ShapeModSource", "Oscillator 1 Shape Modulation Source",
                 "mod_matrix_shape_source_list", "mod_matrix_shape_source_index"),
                ("model", "Lfo_ModSource", "LFO Modulation Source", "mod_matrix_lfo_source_list", "mod_matrix_lfo_source_index"),
                ("model", "Filter_ModSource1", "Low Pass Modulation Source 1", "mod_matrix_filter_source_1_list",
                 "mod_matrix_filter_source_1_index"),
                ("model", "Filter_ModSource2", "Low Pass Modulation Source 2", "mod_matrix_filter_source_2_list",
                 "mod_matrix_filter_source_2_index"),
                ("model", "LP Mod Src 1", "LP Mod Src 1", "mod_matrix_filter_source_1_list", "mod_matrix_filter_source_1_index"),
                ("model", "LP Mod Src 2", "LP Mod Src 2", "mod_matrix_filter_source_2_list", "mod_matrix_filter_source_2_index"),
                ("model", "PitchModulation_Source1", "Pitch Modulation Src 1", "mod_matrix_pitch_source_1_list",
                 "mod_matrix_pitch_source_1_index"),
                ("model", "PitchModulation_Source2", "Pitch Modulation Src 2", "mod_matrix_pitch_source_2_list",
                 "mod_matrix_pitch_source_2_index"),
                ("model", "ModulationMatrix_Target1", "Mod Matrix Destination  1", "mod_matrix_target_1_list",
                 "mod_matrix_target_1_index"),
                ("model", "ModulationMatrix_Target2", "Mod Matrix Destination  2", "mod_matrix_target_2_list",
                 "mod_matrix_target_2_index"),
                ("model", "ModulationMatrix_Target3", "Mod Matrix Destination  3", "mod_matrix_target_3_list",
                 "mod_matrix_target_3_index"),
                ("model", "Global_VoiceMode", "Voice Mode", "voice_mode_list", "voice_mode_index"),
                ("model", "Global_VoiceCount", "Voice Count", "voice_count_list", "voice_count_index"),
                ("int", "Global_PitchBendRange", "PB Range", "pitch_bend_range", 0, 12, " st")],
        options=[("switch", "Osc 2 Wave", "Osc 2 Wave", ["Sin", "Tri", "Sat", "Saw", "Rec"]),
                 ("switch", "Env 2 Cyc On", "Env 2 Cyc On", ["Env", "Cyc"]),
                 ("toggle", "Osc 1", "Osc 1 On"), ("toggle", "Osc 2", "Osc 2 On"), ("toggle", "Osc Retrig", "Osc Retrig On"),
                 ("toggle", "Osc 1 Flt", "Osc 1 Flt On"), ("toggle", "Osc 2 Flt", "Osc 2 Flt On"),
                 ("toggle", "LFO Retrig", "LFO Retrig On"), ("toggle", "Legato", "Legato On"), ("toggle", "Noise", "Noise On"),
                 ("toggle", "Noise Flt", "Noise Flt On"), ("toggle", "Note PB", "Note Pitch Bend On")],
        enable=[("Voice Count", "Voice Mode", "!=1")],
        graphic=dict(regions=[("lr", ("WaveformLeft", "WaveformRight"), {0: (1, 4), 1: (1, 4)}),
                              ("lr", ("FilterLeft", "FilterRight"), {2: (1, 3)}),
                              ("lr", ("Env1Left", "Env1Right"), {3: (0, 3)}),
                              ("lr", ("Env2Left", "Env2Right"), {3: (4, 7)})],
                     focus={"AdjustingWaveform": ["=Osc 1 Wave", "=Osc 2 Wave", "=Osc 1 Shape", "=Osc 1 Oct", "=Osc 2 Oct",
                                                  "=Osc 2 Detune", "=Osc 1 Gain", "=Osc 2 Gain", "=Noise Gain"],
                            "AdjustingFilterHighPass": "=HP Freq", "AdjustingFilterLowPass": ["=LP Freq", "=LP Res"],
                            "AdjustingCyclingEnvelope": ["=Cyc Tilt", "=Cyc Hold", "=Cyc Mode", "=Cyc Rate", "=Cyc Ratio",
                                                         "=Cyc Time", "=Cyc Synced"]},
                     envelope=(["Env 1", "Env 2"], {"Envelope1Focus": ["Env 1"], "Envelope2Focus": ["Env 2"]}),
                     on_change=True)),
    "DrumCell": dict(
        params=[("choice", "Select", ["Sample", "Filter", "Mod", "Env"], 0)],
        options=[("switch", "Env Mode", "Env Mode", ["Trigger", "Gate"]), ("switch", "Mod Src", "Mod Src", ["Velocity", "Slide"]),
                 ("toggle", "Filter", "Filter On"), ("toggle", "PB FX", "FX On"), ("toggle", "Note PB", "Note Pitch Bend On"),
                 ("toggle", "Pitch > Env", "Pitch > Env")],
        graphic=dict(regions=[("lr", ("RangeLeft", "RangeRight"), {0: (1, 3)})])),
    "MultiSampler": dict(
        params=[("choice", "Env Select", ["Amp Env", "Flt Env", "Pitch Env", "Aux Env"], 0),
                ("choice", "Osc Amp/Env", ["Amp", "Env"], 0), ("choice", "Select LFO", ["LFO 1", "LFO 2", "LFO 3"], 0),
                ("choice", "Sources", ["Key", "Vel", "LFO1", "Env"], 0)],
        options=[("switch", "Filter Slope", "Filter Slope", ["12dB", "24dB"]), ("switch", "Osc Mode", "O Mode", ["FM", "AM"]),
                 ("switch", "Glide Mode", "Glide Mode", ["Off", "Port", "Glide"]),
                 ("toggle", "Filter", "F On"), ("toggle", "Shaper", "Shaper On"), ("toggle", "Oscillator", "Osc On"),
                 ("toggle", "Flt Env", "Fe On"), ("toggle", "Pitch Env", "Pe On"), ("toggle", "Aux Env", "Ae On"),
                 ("toggle", "Fixed", "O Fix On"), ("toggle", "LFO 1", "L 1 On"), ("toggle", "LFO 2", "L 2 On"),
                 ("toggle", "LFO 3", "L 3 On"), ("toggle", "L 1 Sync", "L 1 Sync"), ("toggle", "L 2 Sync", "L 2 Sync"),
                 ("toggle", "L 3 Sync", "L 3 Sync"), ("toggle", "L 1 Retrig", "L 1 Retrig"),
                 ("toggle", "L 2 Retrig", "L 2 Retrig"), ("toggle", "L 3 Retrig", "L 3 Retrig")],
        rebind=True),
    "InstrumentMeld": dict(
        params=[("fixed", None, "Selected Engine", ["A", "B"], 0, "selected_engine"),
                ("choice", "Selected Env", ["Amp", "Mod"], 0), ("choice", "LFO1 Effect", ["Effect 1", "Effect 2"], 0),
                ("choice", "Envelope View", ["Time", "Slope"], 0),
                ("flag", "Is Effectively Following Scale", "is_effectively_following_scale"),
                ("choice", "Selected Modulation Page", ["Matrix", "MIDI", "MPE", "Cross"], 0),
                ("fixed", "UnisonVoices", "Stack Voices", ["Off", "2", "3"], 0, "unison_voices"),
                ("fixed", "MonoPoly", "Mono Poly", ["Mono", "Poly"], 0, "mono_poly"),
                ("fixed", "PolyVoices", "Poly Voices", ["2", "3", "4", "5", "6", "8", "12"], 5, "poly_voices")],
        options=[("toggle", "Osc A", "@MeldVoice_EngineA_On"), ("toggle", "Osc B", "@MeldVoice_EngineB_On"),
                 ("toggle", "Filter A", "@MeldVoice_EngineA_Filter_On"), ("toggle", "Filter B", "@MeldVoice_EngineB_Filter_On"),
                 ("switch", "Selected Engine", "Selected Engine", ["A", "B"]),
                 ("toggle", "Link Envelopes", "@MeldVoice_LinkAmpEnvelopes"),
                 ("toggle", "LFO 1 A Sync", "@MeldVoice_EngineA_Lfo1_Sync", "Sync"),
                 ("toggle", "LFO 1 A Retrigger", "@MeldVoice_EngineA_Lfo1_Retrigger", "Retrigger"),
                 ("toggle", "LFO 1 B Sync", "@MeldVoice_EngineB_Lfo1_Sync", "Sync"),
                 ("toggle", "LFO 1 B Retrigger", "@MeldVoice_EngineB_Lfo1_Retrigger", "Retrigger"),
                 ("toggle", "LFO 2 A Sync", "@MeldVoice_EngineA_Lfo2_Sync", "Sync"),
                 ("toggle", "LFO 2 A Retrigger", "@MeldVoice_EngineA_Lfo2_Retrigger", "Retrigger"),
                 ("toggle", "LFO 2 B Sync", "@MeldVoice_EngineB_Lfo2_Sync", "Sync"),
                 ("toggle", "LFO 2 B Retrigger", "@MeldVoice_EngineB_Lfo2_Retrigger", "Retrigger"),
                 ("toggle", "Limiter", "@MeldVoice_LimiterOn"),
                 ("switch", "Glide A", "@MeldVoice_EngineA_GlideMode", ["Porta", "Gliss"]),
                 ("switch", "Glide B", "@MeldVoice_EngineB_GlideMode", ["Porta", "Gliss"]),
                 ("switch", "LFO1 Effect", "LFO1 Effect", ["FX 1", "FX 2"]),
                 ("trigger", "Add to Matrix", "?add_to_matrix_meld"),
                 ("toggle", "Use Scale", "@MeldVoice_UseScale")],
        graphic=dict(regions=[("sw", ("EnvelopeVisualisationStart", "EnvelopeVisualisationWidth",
                                      "EnvelopeVisualisationVisible"), {3: (2, 5)}),
                              ("sw", ("LfoVisualisationStart", "LfoVisualisationWidth", "LfoVisualisationVisible"),
                               {4: (1, 4)})],
                     state={"SelectedEnvelope": "Selected Env", "SelectedEngine": "Selected Engine",
                            "LinkEnvelopes": "@MeldVoice_LinkAmpEnvelopes"},
                     focus={"IsAdjustingLfo": ["^A LFO 1", "^B LFO 1"]},
                     envelope=(["A Amp", "A Mod", "B Amp", "B Mod"], {"EnvelopeFocus": ["A Amp", "A Mod", "B Amp", "B Mod"]}),
                     selection=True)),
    "Operator": dict(graphic=dict(live_component=True)),
    "InstrumentVector": dict(wavetable=True),
    "OriginalSimpler": dict(simpler=True),

    # ---- MIDI effects ----
    "MidiArpeggiator": dict(options_replace=[("toggle", "Use Scale", "Use Current Scale"), ("toggle", "Velocity", "Velocity On"),
                                             ("toggle", "Sync", "Sync On"), ("toggle", "Hold", "Hold On")]),
    "MidiChord": dict(options_replace=[("toggle", "Use Scale", "Use Current Scale"), ("toggle", "Learn", "!is_learning")]),
    "MidiPitcher": dict(options_replace=[("trigger", "Step Down", "?step_down"), ("trigger", "Step Up", "?step_up"),
                                         ("toggle", "Use Scale", "Use Current Scale")]),
    "MidiRandom": dict(options_replace=[("toggle", "Use Scale", "Use Current Scale")]),
    "MidiScale": dict(options_replace=[("toggle", "Use Scale", "Use Current Scale")]),
    "MidiCcControl": dict(options_replace=[("trigger", "Resend", "resend"), ("toggle", "Button", "@Custom A")]),

    # ---- external devices: their routings and latency exist only where Live's API gives them ----
    "ProxyAudioEffectDevice": dict(params=[("routing_channel", "Audio From", "input_routing"),
                                           ("routing_channel", "Audio To", "output_routing")]),
    "ProxyInstrumentDevice": dict(params=[("routing_type", "MIDI To", "output_routing"),
                                          ("routing_channel", "Channel", "output_routing"),
                                          ("routing_channel", "Audio From", "input_routing")]),

    # ---- containers ----
    "MxDeviceAudioEffect": dict(graphic=dict(always=True, max_device=True)),
    "MxDeviceMidiEffect": dict(graphic=dict(always=True, max_device=True)),
    "MxDeviceInstrument": dict(graphic=dict(always=True, max_device=True)),
    "DrumGroupDevice": dict(graphic=dict(generic=True)),
    "InstrumentGroupDevice": dict(graphic=dict(generic=True)),
    "AudioEffectGroupDevice": dict(graphic=dict(generic=True)),
    "MidiEffectGroupDevice": dict(graphic=dict(generic=True)),
    "RackBank2Device": dict(graphic=dict(generic=True)),
}

# devices the page shows with their own parameters only (the banks name them): no decorator, no component
PLAIN = ("Corpus",)
