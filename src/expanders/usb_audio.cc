#include "CoreModules/elements/element_counter.hh"
#include "CoreModules/hub/MMUsbAudio_info.hh"
#include "hub/hub_elements.hh"
#include "hub/jack_alias.hh"
#include "hub/jack_alias_menu.hh"
#include "widgets/4ms/4ms_widgets.hh"
#include "widgets/config_element.hh"
#include <numeric>

namespace MetaModule
{

// The MetaModule's USB audio jacks. Like the Audio Expander, it only marks
// which cables go to the USB jacks when the patch is exported, no actual
// audio comes in or out of this module.
struct UsbAudioModule : MetaModuleHubBase {
	using Info = MMUsbAudioInfo;

	UsbAudioModule()
		: MetaModuleHubBase{0} {
		// Register with VCV the number of elements of each type
		auto cnt = ElementCount::count<Info>();
		config(cnt.num_params, cnt.num_inputs, cnt.num_outputs, cnt.num_lights);

		// hardware io is virtually inverted
		jack_alias.in.resize(cnt.num_outputs);
		jack_alias.out.resize(cnt.num_inputs);

		// Configure elements with VCV
		ConfigElement<Info> creator{this};
		for (auto &element : Info::Elements) {
			std::visit([&creator](auto &el) { creator.config_element(el); }, element);
		}

		for (auto i = 0u; i < cnt.num_outputs; i++)
			outputInfos[i]->description = "Audio from the computer (USB), +/-10V = full scale";
		for (auto i = 0u; i < cnt.num_inputs; i++)
			inputInfos[i]->description = "Audio to the computer (USB), +/-10V = full scale";
	}

	void process(const ProcessArgs &args) override {
	}
};

struct UsbAudioWidget : MetaModuleHubWidget {
	using Info = UsbAudioModule::Info;

	UsbAudioWidget(UsbAudioModule *module)
		: MetaModuleHubWidget{module} {
		using namespace rack;

		setModule(module);
		hubModule = module;
		setPanel(APP->window->loadSvg(rack::asset::plugin(pluginInstance, std::string{Info::svg_filename})));
		addChild(createWidget<ScrewBlack>(rack::math::Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewBlack>(rack::math::Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		HubWidgetCreator<Info> creator(this, module);
		for (auto &element : Info::Elements) {
			std::visit([&creator](auto &el) { creator.create(el); }, element);
		}
	}

	void appendContextMenu(rack::Menu *menu) override {
		using namespace rack;
		menu->addChild(new MenuSeparator());

		std::vector<unsigned> ins(UsbAudio::MaxInJacks);
		std::vector<unsigned> outs(UsbAudio::MaxOutJacks);
		std::iota(ins.begin(), ins.end(), 0u);
		std::iota(outs.begin(), outs.end(), 0u);

		auto jacks = std::vector<JackMenuCategories>{{"USB In ", MetaModuleHubBase::JackDir::In, ins},
													 {"USB Out ", MetaModuleHubBase::JackDir::Out, outs}};
		menu->addChild(createAliasSubmenu(jacks));
	}
};

} // namespace MetaModule

rack::Model *modelMMUsbAudio = rack::createModel<MetaModule::UsbAudioModule, MetaModule::UsbAudioWidget>("MMUsbAudio");
