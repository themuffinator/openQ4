// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "src/ui/retained/State.h"
#include <json/json.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>

using namespace openq4::ui;
static unsigned checks = 0;
static void Check(bool okay, const char* message) {
	++checks;
	if (!okay) { std::fprintf(stderr,"FAIL: %s\n",message); std::exit(1); }
}
static Json::Value Typed(const char* type, Json::Value value, const char* unit = nullptr) {
	Json::Value result; result["type"] = type; result["value"] = std::move(value);
	if (unit) result["unit"] = unit;
	return result;
}
static Json::Value Ref(const char* state) { Json::Value result; result["state"] = state; return result; }
static Json::Value Input() { Json::Value result; result["input"] = "value"; return result; }
static Json::Value Op(const char* op, std::initializer_list<Json::Value> args) {
	Json::Value result; result["op"] = op; result["args"] = Json::Value(Json::arrayValue);
	for (const auto& arg : args) result["args"].append(arg);
	return result;
}
static Json::Value MakeNode(const std::string& id, const char* type = "group") {
	Json::Value result; result["id"] = id; result["type"] = type;
	result["properties"]["display"] = Typed("keyword","block");
	result["properties"]["opacity"] = Typed("number",1);
	result["properties"]["position"] = Typed("keyword",id=="thumb" || id=="content" ? "absolute" : "relative");
	for (const auto* name : {"left","top","width","height"}) result["properties"][name] = Typed("length",20,"dp");
	if (id=="content") result["properties"]["left"] = Typed("length",0,"dp");
	if (std::string(type) == "text") result["properties"]["text"] = Typed("text","#str_label");
	else result["children"] = Json::Value(Json::arrayValue);
	if (std::string(type) == "vector") result["paths"] = Json::Value(Json::arrayValue);
	return result;
}
static Json::Value MakeControl(const char* role, const char* action, Json::Value value, const char* timeline) {
	Json::Value result; result["role"] = role; result["action"] = action; result["label"] = "#str_label";
	if (std::string(role) != "button") result["value"] = std::move(value);
	for (const auto* name : {"default","hover","focus","pressed","disabled"}) result["states"][name] = timeline;
	return result;
}
static Json::Value MakeTimeline(const char* id, const char* node, const char* property = "opacity", Json::Value value = Typed("number",1)) {
	Json::Value result, track; result["id"] = id; result["durationMs"] = 100;
	track["node"] = node; track["property"] = property;
	for (unsigned at : {0u,100u}) { Json::Value key; key["atMs"] = at; key["value"] = value; track["keys"].append(key); }
	result["tracks"].append(track); return result;
}
static void StateDecl(Json::Value& root, const char* id, const char* type, Json::Value value) {
	root["state"][id]["type"] = type; root["state"][id]["initial"] = std::move(value);
}
static Json::Value Fixture() {
	Json::Value root; root["format"] = "retained-ui"; root["version"] = 1; root["id"] = "value-controls";
	StateDecl(root,"flag","boolean",false); StateDecl(root,"mixed","boolean",true);
	StateDecl(root,"brightness","number",1.25); StateDecl(root,"divisor","number",1);
	StateDecl(root,"choice","number",3); StateDecl(root,"available","boolean",true);
	StateDecl(root,"host","number",1); root["state"]["host"]["cvar"] = "r_example";
	root["root"] = MakeNode("root");
	for (const auto& [id,type] : {std::pair{"set-toggle","boolean"},{"set-slider","number"},{"set-choice","number"}}) {
		root["actions"][id]["input"] = type; root["actions"][id]["operation"] = "application.edit";
		root["actions"][id]["arguments"]["value"] = Input();
	}
	root["actions"]["ordinary"]["operation"] = "application.ordinary";
	root["actions"]["ordinary"]["arguments"] = Json::Value(Json::objectValue);
	Json::Value toggle = MakeNode("toggle"); toggle["control"] = MakeControl("toggle","set-toggle",Ref("flag"),"toggle-feedback");
	toggle["control"]["mixed"] = Ref("mixed"); toggle["control"]["parts"]["checked"] = "checked";
	toggle["control"]["parts"]["mixed"] = "mixed-part";
	toggle["children"].append(MakeNode("checked","vector")); toggle["children"].append(MakeNode("mixed-part"));
	root["root"]["children"].append(toggle);
	Json::Value slider = MakeNode("slider"); slider["control"] = MakeControl("slider","set-slider",Op("/",{Ref("brightness"),Ref("divisor")}),"slider-feedback");
	slider["control"]["minimum"] = .5; slider["control"]["maximum"] = 2; slider["control"]["step"] = .1;
	slider["control"]["decimals"] = 2; slider["control"]["orientation"] = "horizontal";
	for (const auto* name : {"track","fill","thumb"}) slider["control"]["parts"][name] = name;
	slider["control"]["parts"]["value"] = "slider-value";
	Json::Value track = MakeNode("track"); track["children"].append(MakeNode("fill")); track["children"].append(MakeNode("thumb"));
	slider["children"].append(track); slider["children"].append(MakeNode("slider-value","text")); root["root"]["children"].append(slider);
	Json::Value choice = MakeNode("choice"); choice["control"] = MakeControl("choice","set-choice",Ref("choice"),"choice-feedback");
	for (const auto* name : {"popup","viewport","content"}) choice["control"]["parts"][name] = name;
	choice["control"]["parts"]["value"] = "choice-value"; choice["control"]["visibleRows"] = 2;
	Json::Value popup = MakeNode("popup"), viewport = MakeNode("viewport"), content = MakeNode("content");
	for (unsigned i = 0; i < 2; ++i) {
		const auto id = std::string("option-")+std::to_string(i);
		Json::Value option, row = MakeNode(id); option["id"] = id; option["node"] = id; option["label"] = "#str_options";
		option["labelIndex"] = i; option["value"] = i == 0 ? 0 : 4;
		if (i == 1) option["enabled"] = Op(">",{Op("/",{Ref("host"),Ref("divisor")}),0});
		for (const auto* part : {"label","selected","highlight"}) {
			option["parts"][part] = id+"-"+part;
			row["children"].append(MakeNode(id+"-"+part,std::string(part)=="label" ? "text" : "group"));
		}
		choice["control"]["options"].append(option); content["children"].append(row);
	}
	viewport["children"].append(content); popup["children"].append(viewport);
	choice["children"].append(popup); choice["children"].append(MakeNode("choice-value","text")); root["root"]["children"].append(choice);
	Json::Value button = MakeNode("button"); button["control"] = MakeControl("button","legacy-opaque-action",{},"button-feedback");
	root["root"]["children"].append(button); root["root"]["children"].append(MakeNode("ordinary-text","text"));
	for (const auto* id : {"toggle","slider","choice","button"}) root["timelines"].append(MakeTimeline((std::string(id)+"-feedback").c_str(),id));
	Json::Value binding; binding["id"] = "ordinary-reading"; binding["node"] = "ordinary-text"; binding["property"] = "text";
	binding["value"] = Op("numberText",{Ref("brightness")}); root["bindings"].append(binding);
	binding["id"] = "available-toggle"; binding["node"] = "toggle"; binding["property"] = "enabled"; binding["value"] = Ref("available"); root["bindings"].append(binding);
	root["presentationVariables"]["metadata"]["type"] = "number"; root["presentationVariables"]["metadata"]["initial"] = 1;
	root["presentationVariables"]["metadata"]["value"] = Ref("brightness");
	return root;
}
static std::string Text(const Json::Value& root) { Json::StreamWriterBuilder writer; writer["indentation"] = ""; writer["precision"] = 17; return Json::writeString(writer,root); }
// A counted list: the first option's text is application state and a state
// count says how many options lead the list, beside an authored label.
static Json::Value CountedFixture() {
	auto root = Fixture();
	StateDecl(root,"name","string",""); StateDecl(root,"count","number",1);
	auto& control = root["root"]["children"][2]["control"];
	control["optionCount"] = Ref("count"); control["options"][0]["label"] = Ref("name"); control["options"][0].removeMember("labelIndex");
	return root;
}
static void Load(Document& document, const Json::Value& root) {
	std::vector<Diagnostic> diagnostics;
	if (!document.Load(Text(root),diagnostics)) for (const auto& d : diagnostics) std::fprintf(stderr,"%s: %s\n",d.pointer.c_str(),d.message.c_str());
	Check(diagnostics.empty(),"valid value-control document compiles");
}
static void Schema() {
	const auto source = Fixture(); Document document; Load(document,source);
	Check(document.Model().FindNode("button")->control->role == ControlRole::Button,"legacy button and opaque action retain default semantics");
	Check(document.Model().actions.at("set-toggle").inputType == 1 && document.Model().actions.at("set-slider").arguments.at("value").inputValue,"typed action input is distinct from application state");
	const auto& choice = std::get<ChoiceSpec>(document.Model().FindNode("choice")->control->widget);
	Check(choice.options.size()==2 && choice.options[1].labelIndex==1 && choice.options[0].enabled.type==1,"authored option identity, translated list index and default availability compile");
	const auto saved = document.Source();
	auto reject = [&](const std::function<void(Json::Value&)>& change) {
		auto invalid = source; change(invalid); std::vector<Diagnostic> diagnostics;
		Check(!document.Load(Text(invalid),diagnostics) && !diagnostics.empty(),"invalid schema rejects with a located diagnostic");
		Check(document.Source()==saved && document.Model().FindNode("slider")->control->role==ControlRole::Slider,"failed load preserves exact source and prior compiled controls");
	};
	reject([](auto& r){r["root"]["children"][0]["control"]["role"]="checkbox-like";});
	{
		// A conditional option's authored label colour is the runtime's; an
		// unconditional option's stays authorable.
		auto bound=[](Json::Value& r,const char* node){
			auto& rows=r["root"]["children"][2]["children"][0]["children"][0]["children"][0]["children"];
			for (Json::ArrayIndex row=0;row<rows.size();++row) for (auto& part:rows[row]["children"]) if (part["id"].asString().ends_with("-label")) {
				Json::Value colour(Json::arrayValue); for (double c:{1.0,1.0,1.0,.88}) colour.append(c);
				part["properties"]["color"]=Typed("color",colour);
			}
			Json::Value binding; binding["id"]=std::string(node)+".colour"; binding["node"]=node; binding["property"]="color";
			binding["value"]=Json::Value(Json::arrayValue); for (double c:{1.0,1.0,1.0,.5}) binding["value"].append(c);
			r["bindings"].append(binding);
		};
		reject([&](auto& r){bound(r,"option-1-label");});
		auto accepted=source; bound(accepted,"option-0-label"); std::vector<Diagnostic> diagnostics;
		Check(document.Load(Text(accepted),diagnostics),"an unconditional option's label colour stays authorable");
		Check(document.Load(Text(source),diagnostics)&&document.Source()==saved,"restore the original schema");
	}
	reject([](auto& r){r["root"]["children"][0]["control"]["value"]=1;});
	reject([](auto& r){r["root"]["children"][0]["control"]["mixed"]=1;});
	reject([](auto& r){r["root"]["children"][0]["control"]["parts"].removeMember("mixed");});
	reject([](auto& r){r["root"]["children"][0]["control"]["value"]=Input();});
	reject([](auto& r){r["bindings"][0]["value"]=Input();});
	reject([](auto& r){r["presentationVariables"]["metadata"]["value"]=Input();});
	reject([](auto& r){r["actions"]["set-slider"].removeMember("input");});
	reject([](auto& r){r["actions"]["set-slider"]["input"]="float";});
	reject([](auto& r){r["actions"]["set-slider"]["input"]="boolean";});
	reject([](auto& r){r["actions"]["set-slider"]["arguments"]["value"]["input"]="state";});
	reject([](auto& r){r["root"]["children"][1]["control"]["action"]="unknown";});
	reject([](auto& r){r["root"]["children"][3]["control"]["action"]="set-slider";});
	reject([](auto& r){Json::Value step;step["op"]="action";step["action"]="set-slider";r["events"]["bad"].append(step);});
	reject([](auto& r){r["root"]["children"][1]["control"]["event"]="event";});
	for (const auto& [field,value] : {std::pair{"minimum",2.0},{"maximum",.5},{"step",0.0},{"step",-.1},{"step",.4},{"step",1e-20}})
		reject([&](auto& r){r["root"]["children"][1]["control"][field]=value;});
	reject([](auto& r){r["root"]["children"][1]["control"]["decimals"]=7;});
	reject([](auto& r){auto& c=r["root"]["children"][1]["control"];c["minimum"]=0;c["maximum"]=999999.9999;c["step"]=1;});
	reject([](auto& r){r["root"]["children"][1]["control"]["orientation"]="diagonal";});
	reject([](auto& r){r["root"]["children"][1]["control"]["parts"]["track"]="root";});
	reject([](auto& r){r["root"]["children"][1]["control"]["parts"]["fill"]="checked";});
	reject([](auto& r){r["root"]["children"][1]["control"]["parts"]["value"]="track";});
	reject([](auto& r){r["root"]["children"][1]["control"]["parts"]["thumb"]="fill";});
	reject([](auto& r){r["root"]["children"][1]["children"][0]["children"][0]["properties"].removeMember("width");});
	reject([](auto& r){r["root"]["children"][1]["children"][0]["children"][1]["properties"]["position"]=Typed("keyword","relative");});
	reject([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["children"][0]["properties"]["position"]=Typed("keyword","relative");});
	reject([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["children"][0]["properties"]["left"]=Typed("length",4,"dp");});
	reject([](auto& r){r["root"]["children"][1]["control"]["orientation"]="vertical";});
	reject([](auto& r){r["root"]["children"][2]["control"]["options"]=Json::Value(Json::arrayValue);});
	reject([](auto& r){auto& options=r["root"]["children"][2]["control"]["options"];options.resize(257);});
	reject([](auto& r){r["root"]["children"][2]["control"]["visibleRows"]=0;});
	reject([](auto& r){r["root"]["children"][2]["control"]["visibleRows"]=33;});
	for (const auto& [field,value] : {std::pair{"id",Json::Value("option-0")},{"value",Json::Value(0)},{"value",Json::Value(false)},
		{ "label",Json::Value("Raw English")},{"labelIndex",Json::Value(256)},{"enabled",Json::Value(1)}})
		reject([&](auto& r){r["root"]["children"][2]["control"]["options"][1][field]=value;});
	reject([](auto& r){r["root"]["children"][2]["control"]["options"][0]["node"]="track";});
	reject([](auto& r){r["root"]["children"][2]["control"]["options"][0]["parts"]["selected"]="option-1-selected";});
	reject([](auto& r){r["root"]["children"][2]["control"]["options"][0]["parts"]["highlight"]="option-0-selected";});
	reject([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["children"][0]["children"][0]["control"]=r["root"]["children"][3]["control"];});
	// Runtime ownership applies independently to ordinary bindings, motion and
	// both direct and semantic aggregate public aliases.
	reject([](auto& r){Json::Value b;b["id"]="collision";b["node"]="fill";b["property"]="width";b["value"]=1;r["bindings"].append(b);});
	reject([](auto& r){r["timelines"].append(MakeTimeline("collision","thumb","left",Typed("length",0,"dp")));});
	reject([](auto& r){r["timelines"].append(MakeTimeline("collision","checked","display",Typed("keyword","block")));});
	reject([](auto& r){Json::Value b;b["id"]="collision";b["node"]="popup";b["property"]="position";b["value"]="relative";r["bindings"].append(b);});
	reject([](auto& r){r["timelines"].append(MakeTimeline("collision","popup","position",Typed("keyword","absolute")));});
	reject([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["properties"]["overflow"]=Typed("keyword","visible");
		Json::Value b;b["id"]="collision";b["node"]="viewport";b["property"]="overflow";b["value"]="hidden";r["bindings"].append(b);});
	reject([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["properties"]["overflow"]=Typed("keyword","visible");
		r["timelines"].append(MakeTimeline("collision","viewport","overflow",Typed("keyword","hidden")));});
	reject([](auto& r){r["aliases"]["collision"]["node"]="slider-value";r["aliases"]["collision"]["property"]="text";});
	reject([](auto& r){r["aliases"]["collision"]["node"]="popup";r["aliases"]["collision"]["property"]="rect";});
	reject([](auto& r){r["aliases"]["collision"]["node"]="checked";r["aliases"]["collision"]["property"]="visible";r["aliases"]["collision"]["shown"]="block";});
	std::vector<Diagnostic> diagnostics;
	Check(!document.ReplaceValue("/root/children/1/control/step","0",diagnostics) && document.Source()==saved,"failed editor step edit preserves exact canonical document");
	Check(document.ReplaceValue("/root/children/1/control/step","0.025",diagnostics),"editor can update a valid decimal step without lowering widget semantics");
	auto vertical = source; vertical["root"]["children"][1]["control"]["orientation"]="vertical";
	vertical["root"]["children"][1]["children"][0]["children"][0]["properties"]["position"]=Typed("keyword","absolute");
	vertical["root"]["children"][1]["children"][0]["children"][0]["properties"]["top"]=Typed("keyword","auto");
	vertical["root"]["children"][1]["children"][0]["children"][0]["properties"]["bottom"]=Typed("length",0,"dp"); Load(document,vertical);
	Check(std::get<SliderSpec>(document.Model().FindNode("slider")->control->widget).vertical,"vertical orientation uses the same typed model");
	// A rainbow slider omits fill and value parts, owns swatch/thumbFill background-color, and checks part placement.
	auto rainbow = source;
	auto& rCtrl = rainbow["root"]["children"][1]["control"];
	rCtrl["rainbow"] = true; rCtrl["minimum"] = 0; rCtrl["maximum"] = 25; rCtrl["step"] = 1; rCtrl["decimals"] = 0;
	rCtrl["parts"].removeMember("fill"); rCtrl["parts"].removeMember("value");
	rCtrl["parts"]["swatch"] = "rail-swatch"; rCtrl["parts"]["thumbFill"] = "thumb-core";
	auto rSwatch = MakeNode("rail-swatch"), rCore = MakeNode("thumb-core");
	Json::Value initColor(Json::arrayValue); for (double c : {0.0, 1.0, 0.0, 1.0}) initColor.append(c);
	rSwatch["properties"]["background-color"] = Typed("color", initColor);
	rCore["properties"]["background-color"] = Typed("color", initColor);
	rainbow["root"]["children"][1]["children"].append(rSwatch);
	rainbow["root"]["children"][1]["children"][0]["children"][1]["children"].append(rCore);
	Load(document,rainbow);
	const auto& rSpec = std::get<SliderSpec>(document.Model().FindNode("slider")->control->widget);
	Check(rSpec.rainbow && rSpec.fill.empty() && rSpec.valueText.empty() && rSpec.swatch=="rail-swatch" && rSpec.thumbFill=="thumb-core",
		"rainbow slider compiles without fill/value and binds swatch/thumbFill");
	const auto rSaved = document.Source();
	auto rejectRainbow = [&](const std::function<void(Json::Value&)>& change) {
		auto invalid = rainbow; change(invalid); std::vector<Diagnostic> d;
		Check(!document.Load(Text(invalid),d) && !d.empty(),"invalid rainbow slider rejects with diagnostic");
		Check(document.Source()==rSaved,"failed rainbow load preserves exact source");
	};
	rejectRainbow([](auto& r){r["root"]["children"][1]["control"]["rainbow"]=1;});
	rejectRainbow([](auto& r){r["root"]["children"][1]["control"]["parts"]["swatch"]="button";});
	rejectRainbow([](auto& r){r["root"]["children"][1]["control"]["parts"]["thumbFill"]="rail-swatch";});
	rejectRainbow([](auto& r){Json::Value b;b["id"]="sw-col";b["node"]="rail-swatch";b["property"]="background-color";b["value"]=Json::Value(Json::arrayValue);for(double c:{1.0,0.0,0.0,1.0})b["value"].append(c);r["bindings"].append(b);});
	rejectRainbow([](auto& r){r["timelines"].append(MakeTimeline("tf-col","thumb-core","background-color",Typed("color",Json::Value(Json::arrayValue))));});
	auto strings=source; strings["state"]["choice"]["type"]="string";strings["state"]["choice"]["initial"]="#str_custom";
	strings["actions"]["set-choice"]["input"]="string";strings["root"]["children"][2]["control"]["options"][0]["value"]="best";
		strings["root"]["children"][2]["control"]["options"][1]["value"]="arb2"; Load(document,strings);
	Check(std::get<ChoiceSpec>(document.Model().FindNode("choice")->control->widget).options[1].value==StateValue(std::string("arb2")),"machine choice values remain opaque strings independent of localized labels");
	const auto counted=CountedFixture(); Load(document,counted);
	const auto& countedSpec=std::get<ChoiceSpec>(document.Model().FindNode("choice")->control->widget);
	Check(countedSpec.optionCount && countedSpec.optionCount->type==0 && countedSpec.options[0].labelState=="name" && countedSpec.options[0].label.empty() &&
		!countedSpec.options[0].labelIndex && countedSpec.options[1].labelState.empty() && countedSpec.options[1].label=="#str_options","state labels and an option count compile beside authored labels");
	const auto countedSaved=document.Source();
	auto rejectCounted=[&](const std::function<void(Json::Value&)>& change) {
		auto invalid=counted; change(invalid); std::vector<Diagnostic> diagnostics;
		Check(!document.Load(Text(invalid),diagnostics) && !diagnostics.empty(),"an invalid counted list rejects with a located diagnostic");
		Check(document.Source()==countedSaved,"a failed counted load preserves the exact source");
	};
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["options"][0]["label"]=Ref("missing");});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["options"][0]["label"]=Ref("count");});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["options"][0]["labelIndex"]=0;});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["options"][0]["label"]["unknown"]=1;});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["optionCount"]=Ref("available");});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["optionCount"]=Ref("name");});
	rejectCounted([](auto& r){r["root"]["children"][2]["control"]["optionCount"]=Input();});
	// The counted list hides options past its count, so each option node
	// needs an explicit display base to return to.
	rejectCounted([](auto& r){r["root"]["children"][2]["children"][0]["children"][0]["children"][0]["children"][0]["properties"].removeMember("display");});
}
static void Inputs() {
	auto fixture=Fixture(); fixture["actions"]["set-slider"]["arguments"]["derived"]=Op("+",{Input(),Ref("brightness")});
	Document document; Load(document,fixture); State state; std::string error; Check(state.Reset(document.Model(),error),"reset input test state");
	ActionInvocation result{"before","before",{{"old",true}}}; const auto original=result;
	StateValue value=1.5; Check(document.Model().ResolveAction("set-slider",state.Variables(),result,error,{},&value),"typed proposal resolves action arguments");
	Check(result.arguments.at("value")==value && result.arguments.at("derived")==StateValue(2.75),"one immutable input participates in bounded expression arithmetic");
	value=2.0; Check(result.arguments.at("value")==StateValue(1.5),"resolved invocation owns captured data after the caller changes its operand");
	auto reject=[&](const char* action,const StateValue* input) {
		result=original; Check(!document.Model().ResolveAction(action,state.Variables(),result,error,{},input) && !error.empty(),"missing extra or malformed operands reject");
		Check(result.action==original.action && result.operation==original.operation && result.arguments==original.arguments,"failed resolution leaves prior invocation unchanged");
	};
	reject("set-slider",nullptr); reject("ordinary",&value); StateValue wrong=true;reject("set-slider",&wrong);
	wrong=std::numeric_limits<double>::infinity();reject("set-slider",&wrong);wrong=1e13;reject("set-slider",&wrong);
	const auto expression=document.Model().actions.at("set-slider").arguments.at("value"); StateValue output=std::string("preserve");
	Check(!EvaluateStateExpression(expression,state.Variables(),output,error) && output==StateValue(std::string("preserve")),"unavailable invocation operand is never read from global state");
	Check(EvaluateStateExpression(expression,state.Variables(),output,error,{},&value) && output==value,"expression accepts an explicit valid operand");
	fixture["actions"]["set-slider"]["arguments"]["last"]=Op("/",{Input(),0}); Load(document,fixture); reject("set-slider",&value);
	Check(document.Model().ResolveAction("ordinary",state.Variables(),result,error),"existing operand-free action resolution is unchanged");
}
static void AtomicReadbacks() {
	Document document; Load(document,Fixture()); State first,second;std::string error;
	Check(first.Reset(document.Model(),error) && second.Reset(document.Model(),error),"independent states initialize all readbacks");
	Check(first.ControlValues().size()==3 && !first.ControlValues().contains("button"),"button semantics do not invent a value cell");
	Check(first.ControlValues().at("toggle").mixed && first.ControlValues().at("choice").enabledOptions==std::vector<bool>({true,true}),"mixed state and ordered option availability evaluate together");
	Check(first.ControlValues().at("choice").value==StateValue(3.0),"unmatched authoritative choice remains unchanged at load");
	Check(first.Set({{"brightness",8.0},{"flag",true},{"mixed",false},{"choice",7.0}},error),"valid custom values are accepted without slider or option coercion");
	Check(first.ControlValues().at("slider").value==StateValue(8.0) && first.ControlValues().at("choice").value==StateValue(7.0),"out-of-range and unmatched readbacks preserve raw typed values");
	Check(second.ControlValues().at("slider").value==StateValue(1.25),"value controls are instance-local");
	const auto revision=first.Revision(); const auto variables=first.Variables(); const auto text=first.Properties().at({"ordinary-text","text"}).text;
	Check(!first.SetCombined({{"divisor",0.0},{"brightness",1.5},{"available",false},{"flag",false}},{{"host",2.0}},error),"one invalid value expression rejects combined application and host update");
	Check(first.Revision()==revision && first.Variables()==variables && first.Properties().at({"ordinary-text","text"}).text==text && first.Enabled().at("toggle"),"failed readback evaluation preserves state, revision, properties and enabled controls");
	Check(first.ControlValues().at("toggle").value==StateValue(true) && first.ControlValues().at("slider").value==StateValue(8.0) && first.Presentation().variables.at("metadata").value.data[0]==8,"failure preserves prior widget and metadata outputs");
	Check(first.Set({{"host",-1.0}},error,true) && first.ControlValues().at("choice").enabledOptions==std::vector<bool>({true,false}),"fresh host snapshot updates option availability without altering selection");
	StateValues application; for (const auto& [id,value]:first.Variables()) if (document.Model().state.at(id).cvar.empty()) application[id]=value;
	Check(second.Restore(application,{{"host",1.0}},error) && second.ControlValues().at("slider").value==StateValue(8.0) && second.ControlValues().at("choice").enabledOptions[1],"restore rebuilds raw values against the receiving host availability");
	const auto restored=second.Variables(); const auto restoredRevision=second.Revision();application["divisor"]=0.0;
	Check(!second.Restore(application,{{"host",1.0}},error) && second.Variables()==restored && second.Revision()==restoredRevision,"invalid restored readbacks leave the receiving instance unchanged");
	// Remove the slider's divide so the failure is specifically an option
	// availability expression after other derived outputs have been staged.
	auto fixture=Fixture();fixture["root"]["children"][1]["control"]["value"]=Ref("brightness");Load(document,fixture);
	Check(second.Reset(document.Model(),error),"initialize option-failure state"); const auto before=second.Variables();
	Check(!second.Set({{"divisor",0.0},{"brightness",2.0}},error) && error.find("Control 'choice'")!=std::string::npos && second.Variables()==before && second.ControlValues().at("slider").value==StateValue(1.25),"invalid option availability rolls back previously staged control values");
	fixture["root"]["children"][2]["control"]["options"][1]["enabled"]=true;
	fixture["root"]["children"][0]["control"]["mixed"]=Op(">",{Op("/",{1,Ref("divisor")}),0});Load(document,fixture);
	Check(second.Reset(document.Model(),error),"initialize mixed-expression failure state");
	Check(!second.Set({{"divisor",0.0}},error) && error.find("Control 'toggle'")!=std::string::npos && second.ControlValues().at("toggle").mixed,"invalid mixed state cannot partially publish");
	// A counted list reads back its labels and a count clamped to the options.
	auto counted=CountedFixture(); Load(document,counted); State countedState;
	Check(countedState.Reset(document.Model(),error),"a counted list initializes its readback");
	const auto read=[&]{ return countedState.ControlValues().at("choice"); };
	Check(read().optionCount==std::size_t(1) && read().optionLabels==std::vector<std::string>({"",""}),"the count and the state label read back, authored labels empty");
	Check(!first.ControlValues().at("choice").optionCount,"an uncounted list reads back no count");
	Check(countedState.Set({{"name",std::string("Display 1: Dell U2720Q")},{"count",5.0}},error) && read().optionCount==std::size_t(2) &&
		read().optionLabels[0]=="Display 1: Dell U2720Q" && read().optionLabels[1].empty(),"labels follow their state and the count clamps to the options");
	Check(countedState.Set({{"count",1.9}},error) && read().optionCount==std::size_t(1),"a fractional count floors");
	Check(countedState.Set({{"count",-3.0}},error) && read().optionCount==std::size_t(0),"a negative count shows no option");
	counted["root"]["children"][2]["control"]["optionCount"]=Op("/",{Ref("count"),Ref("divisor")}); Load(document,counted);
	Check(countedState.Reset(document.Model(),error),"initialize count-expression failure state");
	const auto countedBefore=countedState.Variables();
	Check(!countedState.Set({{"divisor",0.0}},error) && error.find("Control 'choice'")!=std::string::npos && countedState.Variables()==countedBefore,"an invalid count expression cannot partially publish");
}
static void ButtonContexts() {
	auto source = Fixture();
	StateDecl(source,"subject","string","");
	source["root"]["children"][3]["control"]["context"] = Ref("subject");
	Document document; Load(document,source);
	State state; std::string error;
	Check(state.Reset(document.Model(),error) && state.Set({{"subject",std::string("8193")}},error) &&
		state.ControlValues().at("button").value == StateValue(std::string("8193")),"button context evaluates a typed subject");
	Check(state.Set({{"subject",std::string("16385")}},error) && state.ControlValues().at("button").value == StateValue(std::string("16385")),"button context follows authoritative state");
	source["root"]["children"][2]["control"]["context"] = Ref("subject");
	Load(document,source);
	Check(state.Reset(document.Model(),error) && state.Set({{"subject",std::string("catalog-a")}},error) &&
		state.ControlValues().at("choice").context == std::optional<std::string>("catalog-a"),"choice catalog evaluates separately from selected value");
	for (int invalid = 0; invalid < 3; ++invalid) {
		auto bad = source;
		if (invalid == 0) bad["root"]["children"][3]["control"]["context"] = Ref("brightness");
		if (invalid == 1) bad["root"]["children"][3]["control"]["context"] = Ref("absent");
		if (invalid == 2) bad["root"]["children"][0]["control"]["context"] = Ref("subject");
		std::vector<Diagnostic> diagnostics;
		Check(!document.Load(Text(bad),diagnostics) && !diagnostics.empty(),"context rejects wrong types, absent state and unsupported control roles");
	}
}
int main() {
	Schema(); Inputs(); AtomicReadbacks(); ButtonContexts();
	std::printf("UI value-control schema and atomic readbacks passed: %u checks\n",checks);
}
