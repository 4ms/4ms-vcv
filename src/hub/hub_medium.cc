#include "CoreModules/elements/element_counter.hh"
#include "CoreModules/hub/HubMedium_info.hh"
#include "flatbuffers/encode.hh"
#include "hub/buttons.hh"
#include "hub/cpu_load_display.hh"
#include "hub/hub_elements.hh"
#include "hub/knob_set_buttons.hh"
#include "hub/module_alias.hh"
#include "hub/module_load_overlay.hh"
#include "hub/patch_fingerprint.hh"
#include "hub/sent_patch.hh"
#include "hub/wifi_status_poller.hh"
#include "hub_module_widget.hh"
#include "mapping/vcv_patch_file_writer.hh"
#include "network/network.hh"
#include "widgets/config_element.hh"

using namespace rack;

namespace MetaModule
{

struct HubMedium : MetaModuleHubBase {
	using INFO = HubMediumInfo;

	rack::dsp::BooleanTrigger wifibut_trig;
	rack::dsp::BooleanTrigger savebut_trig;

	static constexpr unsigned num_extra_params = 2; //Save Button, Wifi Send Button
	static constexpr auto saveButtonIndex = ElementCount::count<INFO>().num_params;
	static constexpr auto wifiSendButtonIndex = saveButtonIndex + 1;

	HubMedium()
		: MetaModuleHubBase(12) {

		// Register with VCV the number of elements of each type
		auto cnt = ElementCount::count<INFO>();
		config(cnt.num_params + num_extra_params, cnt.num_inputs, cnt.num_outputs, cnt.num_lights);

		// hardware io is virtually inverted
		jack_alias.in.resize(cnt.num_outputs);
		jack_alias.out.resize(cnt.num_inputs);

		// Configure elements with VCV
		ConfigElement<INFO> creator{this};
		for (auto &element : INFO::Elements) {
			std::visit([&creator](auto &el) { creator.config_element(el); }, element);
		}

		savebut_trig.reset();
		wifibut_trig.reset();

		configButton(saveButtonIndex, "Save Patch");
		configButton(wifiSendButtonIndex, "Send Patch over Wi-Fi");
	}

	void process(const ProcessArgs &args) override {
		processMaps();

		if (savebut_trig.process(params[saveButtonIndex].getValue() > 0.5f)) {
			should_save = true;
		}

		if (wifibut_trig.process(params[wifiSendButtonIndex].getValue() > 0.5f)) {
			should_send_wifi = true;
		}
	}

private:
	constexpr static auto indices = ElementCount::get_indices<INFO>();

	constexpr static ElementCount::Indices index(INFO::Elem el) {
		auto element_idx = static_cast<std::underlying_type_t<INFO::Elem>>(el);
		return indices[element_idx];
	}
};

struct HubMediumWidget : MetaModuleHubWidget {

	using INFO = HubMediumInfo;
	static constexpr float kTextOffset = 5;
	static constexpr unsigned kMaxKnobSetNameChars = 16;

	MetaModule::LabelDelay *wifiResponseLabel;

	rack::Label *statusText;
	KnobSetButtonGroup *knobSetButtons;
	TextField *knobSetNameField;

	LedDisplayTextField *patchName;
	LedDisplayTextField *patchDesc;

	HubWifiButton *wifiSendButton;
	MetaModule::LabelOverlay *wifiConnectionLabel;
	CpuLoadDisplay *cpuLoadLabel = nullptr;
	static inline unsigned numHubWidgets = 0;

	HubSaveButton *saveButton;

	ModuleAliasContainer *aliasContainer = nullptr;
	ModuleLoadContainer *moduleLoadContainer = nullptr;

	// What this Hub last sent over Wi-Fi, to match per-module loads to modules
	std::optional<SentPatch> sentPatch;
	std::set<int64_t> rackModuleIds;
	unsigned moduleLoadUpdateCounter = 0;

	std::string lastPatchFilePath;

	std::string wifiConnectionText;

	const std::vector<std::string> volumeLabels = {"Internal", "USB", "Card"};
	static inline const std::vector<std::string> cpuMonitorLabels = {"Off", "Total", "Total + per module"};
	const std::vector<std::string> mappingModeLabels = {
		"All", "Left & Right Only", "Right Only", "Left Only", "Connected"};

	HubMediumWidget(HubMedium *module)
		: MetaModuleHubWidget{module} {
		setModule(module);

		if (hubModule != nullptr) {

			hubModule->updatePatchName = [this] {
				hubModule->patchNameText = patchName->text;
				hubModule->patchDescText = patchDesc->text;
			};

			wifiConnectionText = formatWifiStatus();

			aliasContainer = new ModuleAliasContainer(hubModule);
			APP->scene->rack->addChild(aliasContainer);

			moduleLoadContainer = new ModuleLoadContainer;
			moduleLoadContainer->wideLabelModuleId = hubModule->id;
			APP->scene->rack->addChild(moduleLoadContainer);
		}

		setPanel(APP->window->loadSvg(asset::plugin(pluginInstance, "res/modules/HubMedium_artwork.svg")));
		addChild(createWidget<ScrewBlack>(rack::math::Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(rack::math::Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(rack::math::Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewBlack>(
			rack::math::Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		patchName = createWidget<TextField>(rack::mm2px(rack::math::Vec(36.1, 9.5)));
		if (hubModule != nullptr && hubModule->patchNameText.length() > 0)
			patchName->setText(this->hubModule->patchNameText);
		else
			patchName->setText("Enter Patch Name");
		patchName->placeholder = "Enter Patch Name";
		patchName->color = rack::color::BLACK;
		patchName->box.size = {rack::mm2px(rack::math::Vec(57.7f, 10.0f))};
		patchName->cursor = 0;
		addChild(patchName);

		patchDesc = createWidget<TextField>(rack::mm2px(rack::math::Vec(36.4, 18.f)));
		if (hubModule != nullptr && hubModule->patchDescText.length() > 0)
			patchDesc->setText(this->hubModule->patchDescText);
		else
			patchDesc->setText("Patch Description");
		patchDesc->placeholder = "Patch Description";
		patchDesc->color = rack::color::BLACK;
		patchDesc->box.size = {rack::mm2px(rack::math::Vec(57.7f, 31.3f))};
		patchDesc->multiline = true;
		patchDesc->cursor = 0;
		// addChild(patchDesc);

		auto knobSetTitle = createWidget<Label>(rack::mm2px(rack::math::Vec(36.4, 50.5)));
		knobSetTitle->color = rack::color::BLACK;
		knobSetTitle->text = "Knob Set:";
		knobSetTitle->fontSize = 10;
		addChild(knobSetTitle);

		knobSetNameField = new TextField{[this](std::string &text) {
											 auto idx = hubModule->mappings.getActiveKnobSetIdx();
											 hubModule->mappings.setKnobSetName(idx, text);
										 },
										 kMaxKnobSetNameChars};
		knobSetNameField->box.pos = rack::mm2px(rack::math::Vec(52.0, 49.0));
		knobSetNameField->box.size = {rack::mm2px(rack::math::Vec(40.f, 7.f))};
		knobSetNameField->text = "";
		knobSetNameField->color = rack::color::BLACK;
		knobSetNameField->cursor = 0;
		addChild(knobSetNameField);

		knobSetButtons = new KnobSetButtonGroup(
			[this](unsigned idx) {
				hubModule->mappings.changeActiveKnobSet(idx, ShouldLock::Yes);
				// scan patch for button expanders
				hubModule->change_button_expander_knobset(idx, ShouldLock::Yes);

				updateKnobSetLabel();
			},
			rack::mm2px(rack::Vec(39.5, 57.5)));
		addChild(knobSetButtons);
		updateKnobSetLabel();

		// create widgets from all elements
		HubWidgetCreator<INFO> creator(this, module);
		for (auto &element : INFO::Elements) {
			std::visit([&creator](auto &el) { creator.create(el); }, element);
		}

		// Add the Save button
		saveButton =
			createParamCentered<HubSaveButton>(rack::math::Vec(358.5f, 38.57f), module, HubMedium::saveButtonIndex);
		addParam(saveButton);

		// Wifi
		wifiSendButton = new HubWifiButton();
		wifiSendButton->box.pos = rack::math::Vec(318.f, 38.57f);
		wifiSendButton->app::ParamWidget::module = module;
		wifiSendButton->app::ParamWidget::paramId = HubMedium::wifiSendButtonIndex;
		wifiSendButton->initParamQuantity();
		wifiSendButton->box.pos = wifiSendButton->box.pos.minus(wifiSendButton->box.size.div(2));
		wifiSendButton->getLight()->setBrightnesses({0.5f});
		addParam(wifiSendButton);

		wifiConnectionLabel = new LabelOverlay();
		wifiConnectionLabel->box.pos = rack::mm2px(rack::math::Vec(36.4, 18.f));
		wifiConnectionLabel->text = formatWifiStatus();
		wifiConnectionLabel->color = nvgRGB(0x00, 0x33, 0x66);
		wifiConnectionLabel->box.size = {rack::mm2px(rack::math::Vec(57.7f, 31.3f))};
		wifiConnectionLabel->hide();

		wifiResponseLabel = new LabelDelay(patchName);
		wifiResponseLabel->box.pos = rack::mm2px(rack::math::Vec(36.1, 9.5));
		wifiResponseLabel->box.size = rack::mm2px(rack::math::Vec(57.7f, 10.0f));
		wifiResponseLabel->color = nvgRGB(0x00, 0x33, 0x66);
		wifiResponseLabel->text = "";
		addChild(wifiResponseLabel);

		addChild(wifiConnectionLabel);
		addChild(patchDesc);
		wifiSendButton->setLabels(wifiConnectionLabel, patchDesc);

		// MetaModule CPU load, below the Wi-Fi icon
		cpuLoadLabel = createWidget<CpuLoadDisplay>(rack::math::Vec(318.f - 20.f, 71.f));
		cpuLoadLabel->box.size = {40.f, 20.f};
		cpuLoadLabel->hide();
		addChild(cpuLoadLabel);

		if (hubModule != nullptr) {
			numHubWidgets++;
			updateWifiStatusPolling();
		}
	}

	~HubMediumWidget() {
		if (aliasContainer) {
			APP->scene->rack->removeChild(aliasContainer);
			delete aliasContainer;
		}

		if (moduleLoadContainer) {
			APP->scene->rack->removeChild(moduleLoadContainer);
			delete moduleLoadContainer;
		}

		if (hubModule != nullptr) {
			numHubWidgets--;
			updateWifiStatusPolling();
		}
	}

	// Poll only while the option is on, an address is set, and a Hub is in the rack
	static void updateWifiStatusPolling() {
		auto &poller = WifiStatusPoller::instance();
		poller.set_url(pluginSettings.wifiUrl);
		poller.set_include_modules(pluginSettings.wifiCpuMonitor == CpuMonitor::TotalAndPerModule);
		poller.set_active(pluginSettings.wifiCpuMonitor != CpuMonitor::Off && pluginSettings.wifiUrl.length() &&
						  numHubWidgets > 0);
	}

	std::string cleanupPatchName(std::string patchnm) {
		if (patchnm == "" || patchnm == "Enter Patch Name") {
			patchnm = "Untitled Patch " + std::to_string(MathTools::randomNumber<unsigned int>(100, 999));
		}

		ReplaceString patchStructName{patchnm};
		// Remove slashes, colons, quotes, and replace dots with _
		patchStructName.replace_all("/", "")
			.replace_all("\\", "")
			.replace_all("\"", "")
			.replace_all("'", "")
			.replace_all(":", "")
			.replace_all(".", "_");

		return patchStructName.str;
	}

	void writePatchFile() {
		auto patchStructName = cleanupPatchName(patchName->text);

		osdialog_filters *filters = osdialog_filters_parse("Metamodule Patch File (.yml):yml");
		DEFER({ osdialog_filters_free(filters); });

		std::string dir = lastPatchFilePath;
		if (dir == "")
			dir = rack::asset::userDir.c_str();

		char *filename = osdialog_file(OSDIALOG_SAVE, dir.c_str(), patchStructName.c_str(), filters);
		if (!filename)
			return;

		std::string patchFileName = filename;
		DEFER({ free(filename); });

		if (rack::system::getExtension(rack::system::getFilename(patchFileName)) != ".yml") {
			patchFileName += ".yml";
		}

		lastPatchFilePath = rack::system::getDirectory(patchFileName);

		patchName->text = rack::system::getStem(filename);

		using PatchFileWriter = VCVPatchFileWriter<HubMedium::MaxMapsPerPot, MaxKnobSets>;
		auto yml = PatchFileWriter::createPatchYml({hubModule->id,
													hubModule->mappings,
													hubModule->jack_alias,
													patchName->text,
													patchDesc->text,
													hubModule->mappingMode,
													hubModule->sampleRateNums[hubModule->suggested_samplerate_idx],
													hubModule->blockSizeNums[hubModule->suggested_blocksize_idx],
													hubModule->use_glue_labels,
													hubModule->use_builtin_midi,
													hubModule->module_aliases,
													hubModule->auto_map_audio_outs});
		PatchFileWriter::writeToFile(patchFileName, yml);
	}

	void wifiSendPatchFile() {
		auto patchFileName = cleanupPatchName(patchName->text);
		patchName->text = rack::system::getStem(patchFileName);

		if (rack::system::getExtension(rack::system::getFilename(patchFileName)) != ".yml") {
			patchFileName += ".yml";
		}

		using PatchFileWriter = VCVPatchFileWriter<HubMedium::MaxMapsPerPot, MaxKnobSets>;
		std::map<int64_t, uint16_t> idMap;
		std::vector<std::string> slugs;
		auto yml = PatchFileWriter::createPatchYml({hubModule->id,
													hubModule->mappings,
													hubModule->jack_alias,
													patchName->text,
													patchDesc->text,
													hubModule->mappingMode,
													hubModule->sampleRateNums[hubModule->suggested_samplerate_idx],
													hubModule->blockSizeNums[hubModule->suggested_blocksize_idx],
													hubModule->use_glue_labels,
													hubModule->use_builtin_midi,
													hubModule->module_aliases,
													hubModule->auto_map_audio_outs,
													&idMap,
													&slugs});
		if (yml.size() > 256 * 1024 && pluginSettings.wifiVolume == Volume::Internal) {
			wifiResponseLabel->showFor(180);
			wifiResponseLabel->text = "File too large for Internal: max is 256kB";
			return;
		}
		if (yml.size() > 1024 * 1024) {
			wifiResponseLabel->showFor(180);
			wifiResponseLabel->text = "File too large: max is 1MB";
			return;
		}

		wifiResponseLabel->text = "Sending patch file...";

		std::string vol_string = (size_t)pluginSettings.wifiVolume < volumeLabels.size() ? volumeLabels[pluginSettings.wifiVolume] : "Card";

		auto encoded = FlatBuffers::encode_file(patchFileName, yml, vol_string, pluginSettings.wifiLoadAfterSend);
		auto response_message = network::requestRaw(rack::network::Method::METHOD_POST, pluginSettings.wifiUrl + "/action", encoded);
		auto [success, response] = FlatBuffers::decode_response(response_message);

		wifiResponseLabel->showFor(120);
		if (success) {
			wifiResponseLabel->text =
				FlatBuffers::decode_load_requested(response_message) ? "Sent patch file, loading" : "Sent patch file";

			auto ids = APP->engine->getModuleIds();
			sentPatch = SentPatch{std::move(idMap), {ids.begin(), ids.end()}, patch_fingerprint(slugs)};
		} else {
			wifiResponseLabel->text = "Failed";
		}

		if (response.length())
			wifiResponseLabel->text += ": " + response;
	}

	void promptWifiUrl() {
		auto addr = osdialog_prompt(
			osdialog_message_level::OSDIALOG_INFO, "Enter the address (e.g. http://192.168.1.22)", pluginSettings.wifiUrl.c_str());

		if (addr) {
			//TODO: ensure is just http://\d.\d.\d.\d[/]?
			std::string testWifiUrl = addr;

			if (testWifiUrl.starts_with("https://")) {
				testWifiUrl = "http://" + testWifiUrl.substr(8);
			}
			if (!testWifiUrl.starts_with("http://")) {
				testWifiUrl = "http://" + testWifiUrl;
			}
			if (testWifiUrl.length() >= 14) { //smallest IP: http://1.2.3.4 is 14 chars
				pluginSettings.wifiUrl = testWifiUrl;
				wifiConnectionLabel->text = formatWifiStatus();
				updateWifiStatusPolling();
			} else {
				wifiResponseLabel->text = "Not a valid address";
				wifiResponseLabel->showFor(120);
			}
			free(addr);
		}
	}

	void appendContextMenu(rack::Menu *menu) override {
		using namespace rack;
		menu->addChild(new MenuSeparator());
		menu->addChild(createIndexSubmenuItem(
			"Include modules from:",
			mappingModeLabels,
			[this]() { return hubModule->mappingMode; },
			[this](size_t index) { hubModule->setMappingMode(index); }));
		menu->addChild(new MenuSeparator());
		menu->addChild(createMenuItem("Set Wi-Fi Expander address", "", [this]() { promptWifiUrl(); }));
		menu->addChild(createIndexSubmenuItem(
			"Wi-Fi sends to:",
			volumeLabels,
			[]() { return pluginSettings.wifiVolume; },
			[this](size_t index) {
				pluginSettings.wifiVolume = Volume(index);
				wifiConnectionLabel->text = formatWifiStatus();
			}));
		menu->addChild(createBoolMenuItem(
			"Load patch after send",
			"",
			[]() { return pluginSettings.wifiLoadAfterSend; },
			[](bool load) { pluginSettings.wifiLoadAfterSend = load; }));
		menu->addChild(createIndexSubmenuItem(
			"Wi-Fi live CPU load monitor",
			cpuMonitorLabels,
			[]() { return (size_t)pluginSettings.wifiCpuMonitor; },
			[](size_t index) {
				pluginSettings.wifiCpuMonitor = CpuMonitor(index);
				updateWifiStatusPolling();
			}));

		menu->addChild(new MenuSeparator());

		auto jacks =
			std::vector<JackMenuCategories>{{"Input ", MetaModuleHubBase::JackDir::In, {0, 1, 2, 3, 4, 5}},
											{"Gate ", MetaModuleHubBase::JackDir::In, {6, 7}},
											{"Output ", MetaModuleHubBase::JackDir::Out, {0, 1, 2, 3, 4, 5, 6, 7}}};
		menu->addChild(createAliasSubmenu(jacks));

		menu->addChild(new MenuSeparator());

		auto knobset_menu = createSubmenuItem("Mapped Knob Sets", "", [this](Menu *menu) {
			for (unsigned knobset_idx = 0; knobset_idx < hubModule->MaxKnobSets; knobset_idx++) {
				if (knobset_idx)
					menu->addChild(new MenuSeparator());

				menu->addChild(createCheckMenuItem(
					string::f("Knob Set %d", knobset_idx + 1),
					"",
					[=, this]() { return hubModule->mappings.getActiveKnobSetIdx() == knobset_idx; },
					[=, this]() {
						hubModule->mappings.changeActiveKnobSet(knobset_idx, ShouldLock::Yes);
						hubModule->change_button_expander_knobset(knobset_idx, ShouldLock::Yes);
						updateKnobSetLabel();
					}));

				menu->addChild(new KnobSetNameMenuItem{[this](unsigned idx, std::string const &text) {
														   hubModule->mappings.setKnobSetName(idx, text);
														   updateKnobSetLabel();
													   },
													   knobset_idx,
													   hubModule->mappings.getKnobSetName(knobset_idx),
													   kMaxKnobSetNameChars});
			}
		});
		menu->addChild(knobset_menu);

		menu->addChild(new MenuSeparator());

		auto module_alias_menu = createSubmenuItem("Module Aliases", "", [this](Menu *menu) {
			auto engine = APP->engine;

			struct ModuleEntry {
				rack::app::ModuleWidget *widget;
				rack::Module *module;
			};
			std::vector<ModuleEntry> entries;

			auto addIfRegular = [&](rack::Module *module) {
				if (!ModuleDirectory::isRegularModule(module, hubModule->use_builtin_midi))
					return;
				auto *mw = APP->scene->rack->getModule(module->getId());
				if (mw)
					entries.push_back({mw, module});
			};

			if (hubModule->mappingMode == MappingMode::ALL) {
				for (auto id : engine->getModuleIds())
					addIfRegular(engine->getModule(id));

			} else if (hubModule->mappingMode == MappingMode::CONNECTED) {
				std::set<int64_t> connected;
				connected.insert(hubModule->id);
				auto cable_ids = engine->getCableIds();
				unsigned num_found = 0;
				while (connected.size() != num_found) {
					num_found = connected.size();
					for (auto cable_id : cable_ids) {
						auto *cable = engine->getCable(cable_id);
						if (cable->inputModule && cable->outputModule) {
							auto in_id = cable->inputModule->getId();
							auto out_id = cable->outputModule->getId();
							if (connected.count(in_id))
								connected.insert(out_id);
							else if (connected.count(out_id))
								connected.insert(in_id);
						}
					}
				}
				for (auto id : connected)
					addIfRegular(engine->getModule(id));

			} else {
				if (hubModule->mappingMode == MappingMode::LEFTRIGHT || hubModule->mappingMode == MappingMode::LEFT) {
					auto *module = engine->getModule(hubModule->id);
					while (module) {
						addIfRegular(module);
						if (module->leftExpander.moduleId < 0)
							break;
						module = module->leftExpander.module;
					}
				}
				if (hubModule->mappingMode == MappingMode::LEFTRIGHT || hubModule->mappingMode == MappingMode::RIGHT) {
					auto *module = engine->getModule(hubModule->id);
					while (module) {
						addIfRegular(module);
						if (module->rightExpander.moduleId < 0)
							break;
						module = module->rightExpander.module;
					}
				}
			}

			std::sort(entries.begin(), entries.end(), [](auto &a, auto &b) {
				auto pa = a.widget->getBox().pos;
				auto pb = b.widget->getBox().pos;
				if (pa.y != pb.y)
					return pa.y < pb.y;
				return pa.x < pb.x;
			});

			if (entries.empty()) {
				menu->addChild(createMenuLabel("No modules in patch"));
				return;
			}

			std::map<std::string, int> nameCount;
			for (auto &e : entries)
				nameCount[e.module->model->plugin->name + " " + e.module->model->name]++;

			std::map<std::string, int> nameIdx;
			bool first = true;
			for (auto &e : entries) {
				int64_t moduleId = e.module->getId();
				std::string baseName = e.module->model->plugin->name + " " + e.module->model->name;
				nameIdx[baseName]++;
				std::string label = baseName;
				if (nameCount[baseName] > 1)
					label += " " + std::to_string(nameIdx[baseName]);

				std::string currentAlias;
				if (auto it = hubModule->module_aliases.find(moduleId); it != hubModule->module_aliases.end())
					currentAlias = it->second;

				if (!first)
					menu->addChild(new MenuSeparator());
				first = false;

				menu->addChild(new ModuleAliasHeaderLabel{label, moduleId, aliasContainer});

				menu->addChild(new ModuleAliasMenuItem{[this](int64_t id, std::string const &text) {
														   if (!hubModule->module_alias_colors.count(id))
															   hubModule->module_alias_colors[id] =
																   hubModule->module_alias_colors.size();
														   hubModule->module_aliases[id] = text;
													   },
													   moduleId,
													   currentAlias,
													   aliasContainer});

				menu->addChild(new ModuleAliasColorMenuItem{moduleId, hubModule, aliasContainer});
			}
		});
		menu->addChild(module_alias_menu);

		menu->addChild(createCheckMenuItem(
			"Use stoermelder GLUE labels for module aliases",
			"",
			[this]() { return hubModule->use_glue_labels; },
			[this]() { hubModule->setUseGlueLabels(!hubModule->use_glue_labels); }));

		menu->addChild(new MenuSeparator());

		auto sugg_samplerate = createIndexSubmenuItem(
			"Suggested sample rate",
			hubModule->sampleRates,
			[this]() { return hubModule->suggested_samplerate_idx; },
			[this](int idx) { hubModule->suggested_samplerate_idx = idx; });
		menu->addChild(sugg_samplerate);

		auto sugg_blocksize = createIndexSubmenuItem(
			"Suggested block size",
			hubModule->blockSizes,
			[this]() { return hubModule->suggested_blocksize_idx; },
			[this](int idx) { hubModule->suggested_blocksize_idx = idx; });
		menu->addChild(sugg_blocksize);

		menu->addChild(new MenuSeparator());
		menu->addChild(createCheckMenuItem(
			"Use built-in MIDI",
			"",
			[this]() { return hubModule->use_builtin_midi; },
			[this]() { hubModule->setUseBuiltinMidi(true); }));
		menu->addChild(createCheckMenuItem(
			"Use RackCore MIDI",
			"",
			[this]() { return !hubModule->use_builtin_midi; },
			[this]() { hubModule->setUseBuiltinMidi(false); }));
		menu->addChild(new MenuSeparator());
		menu->addChild(createCheckMenuItem(
			"Automatically map AudioInterface to panel outs",
			"",
			[this]() { return hubModule->auto_map_audio_outs; },
			[this]() { hubModule->setAutoMapAudioOuts(!hubModule->auto_map_audio_outs); }));
	}

	std::string formatWifiStatus() {
		return "Wi-Fi Connection:\n" + pluginSettings.wifiUrl + "\n" +
			   "Copy patch to: " + (size_t(pluginSettings.wifiVolume) < volumeLabels.size() ? volumeLabels[pluginSettings.wifiVolume] : "");
	}

	void updateKnobSetLabel() {
		if (!hubModule || !knobSetNameField || !knobSetButtons)
			return;

		auto activeKnobSetIdx = hubModule->mappings.getActiveKnobSetIdx();
		if (auto name = hubModule->mappings.getActiveKnobSetName(); name.length() > 0) {
			knobSetNameField->text = name;
		} else {
			knobSetNameField->text = rack::string::f("Knob Set %d", activeKnobSetIdx + 1);
		}

		knobSetButtons->active_idx = activeKnobSetIdx;
	}

	// Texts under each module from the latest per-module loads
	void updateModuleLoads() {
		bool show = hubModule && pluginSettings.wifiCpuMonitor == CpuMonitor::TotalAndPerModule;
		moduleLoadContainer->setVisible(show);
		if (!show) {
			moduleLoadContainer->clear();
			return;
		}

		// No need to update every frame
		if (moduleLoadUpdateCounter++ % 10 != 0)
			return;

		auto ids = APP->engine->getModuleIds();
		rackModuleIds = {ids.begin(), ids.end()};

		auto status = WifiStatusPoller::instance().latest();
		auto state = sync_state(sentPatch, rackModuleIds, status);

		std::map<int64_t, std::string> texts;

		if (sentPatch) {
			for (auto const &[vcvId, patchId] : sentPatch->id_map) {
				if (patchId == 0)
					continue; // the Hub shows the overhead instead
				texts[vcvId] = state == SyncState::Synced ?
								   format_module_label(module_load_for(*sentPatch, *status, vcvId),
													   module_core_for(*sentPatch, *status, vcvId)) :
								   format_module_load(std::nullopt);
			}
		}

		auto &poller = WifiStatusPoller::instance();
		if (state == SyncState::FirmwareUnsupported)
			texts[hubModule->id] = "Update MetaModule Firmware";
		else if (poller.metamodule_not_answering())
			texts[hubModule->id] = poller.metamodule_has_answered() ? "MetaModule not answering" :
																	  "MetaModule starting or firmware too old";
		else if (state == SyncState::NotSynced)
			texts[hubModule->id] = "Send patch to sync with MetaModule";
		else if (state == SyncState::Synced)
			texts[hubModule->id] = format_hub_loads(*status);
		else
			texts[hubModule->id] = "Overhead " + format_module_load(std::nullopt);

		moduleLoadContainer->setTexts(texts);
	}

	void step() override {
		if (moduleLoadContainer)
			updateModuleLoads();

		if (cpuLoadLabel) {
			bool showCpuLoad = hubModule && pluginSettings.wifiCpuMonitor != CpuMonitor::Off;
			cpuLoadLabel->setVisible(showCpuLoad);
			if (showCpuLoad)
				cpuLoadLabel->value = format_cpu_badge(WifiStatusPoller::instance().latest());
		}

		if (pluginSettings.wifiUrl.length() > 13)
			wifiSendButton->getLight()->setBrightnesses({0.50f});
		else
			wifiSendButton->getLight()->setBrightnesses({0.f});

		if (hubModule) {
			if (hubModule->should_save) {
				hubModule->should_save = false;
				writePatchFile();
			}

			if (hubModule->should_send_wifi) {
				hubModule->should_send_wifi = false;
				if (pluginSettings.wifiUrl.length()) {
					wifiSendPatchFile();
				} else {
					promptWifiUrl();
					if (pluginSettings.wifiUrl.length()) {
						wifiSendPatchFile();
					}
				}
			}
		}
		MetaModuleHubWidget::step();
	}
};

} // namespace MetaModule

rack::Model *modelHubMedium = rack::createModel<MetaModule::HubMedium, MetaModule::HubMediumWidget>("HubMedium");
