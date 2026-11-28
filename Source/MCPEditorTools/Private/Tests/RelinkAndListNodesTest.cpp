#include "Misc/AutomationTest.h"
#include "MCPEditorToolsToolset.h"
#include "MCPTestUtils.h"
#include "K2Node_CallFunction.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet/KismetStringLibrary.h"
#include "EdGraphSchema_K2.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMCPRelinkNodeOutputsTest, "MCPEditorTools.RelinkNodeOutputs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMCPListNodesByTypeTest, "MCPEditorTools.ListNodesByType",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace
{
	UK2Node_CallFunction* RelinkAddCall(UEdGraph* Graph, UClass* Lib, FName Func)
	{
		UK2Node_CallFunction* Node = NewObject<UK2Node_CallFunction>(Graph);
		Node->SetFromFunction(Lib->FindFunctionByName(Func));
		Graph->AddNode(Node, false, false);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		return Node;
	}

	/** Two string sources (Concat) and three Print nodes; the first Concat feeds all three prints. */
	struct FRelinkFixture
	{
		UBlueprint* BP = nullptr;
		UEdGraph* Graph = nullptr;
		UK2Node_CallFunction* OldSrc = nullptr;
		UK2Node_CallFunction* NewSrc = nullptr;
		UK2Node_CallFunction* Print[3] = { nullptr, nullptr, nullptr };

		bool Build(const FString& Name)
		{
			BP = MCPTestUtils::CreateTempActorBlueprint(Name);
			if (!BP) { return false; }
			Graph = FBlueprintEditorUtils::FindEventGraph(BP);
			OldSrc = RelinkAddCall(Graph, UKismetStringLibrary::StaticClass(), GET_FUNCTION_NAME_CHECKED(UKismetStringLibrary, Concat_StrStr));
			NewSrc = RelinkAddCall(Graph, UKismetStringLibrary::StaticClass(), GET_FUNCTION_NAME_CHECKED(UKismetStringLibrary, Concat_StrStr));
			for (UK2Node_CallFunction*& P : Print)
			{
				P = RelinkAddCall(Graph, UKismetSystemLibrary::StaticClass(), GET_FUNCTION_NAME_CHECKED(UKismetSystemLibrary, PrintString));
				GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(OldSrc->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue), P->FindPinChecked(TEXT("InString")));
			}
			return true;
		}
	};
}

bool FMCPRelinkNodeOutputsTest::RunTest(const FString& Parameters)
{
	FRelinkFixture F;
	if (!TestTrue(TEXT("fixture built"), F.Build(TEXT("BP_Temp_Relink")))) { return false; }
	const FString Path = MCPTestUtils::PathOf(F.BP);
	const FString G = F.Graph->GetName();
	UEdGraphPin* OldOut = F.OldSrc->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue);
	UEdGraphPin* NewOut = F.NewSrc->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue);
	TestEqual(TEXT("start: old source feeds 3 consumers"), OldOut->LinkedTo.Num(), 3);

	// loud failures change nothing
	TestTrue(TEXT("unknown node is an error"), UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, TEXT("NoNode"), TEXT("ReturnValue"), F.NewSrc->GetName(), TEXT("ReturnValue"), false).StartsWith(TEXT("ERROR")));
	const FString BadPin = UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, F.OldSrc->GetName(), TEXT("NoPin"), F.NewSrc->GetName(), TEXT("ReturnValue"), false);
	TestTrue(TEXT("unknown pin is an error"), BadPin.StartsWith(TEXT("ERROR")));
	TestTrue(TEXT("error lists the real output pins"), BadPin.Contains(TEXT("ReturnValue")));
	TestTrue(TEXT("same pin is refused"), UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, F.OldSrc->GetName(), TEXT("ReturnValue"), F.OldSrc->GetName(), TEXT("ReturnValue"), false).StartsWith(TEXT("ERROR")));
	const FString Mismatch = UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, F.OldSrc->GetName(), TEXT("ReturnValue"), F.Print[0]->GetName(), TEXT("then"), false);
	TestTrue(TEXT("exec target for string consumers is refused by the schema"), Mismatch.StartsWith(TEXT("ERROR")) && Mismatch.Contains(TEXT("nothing moved")));
	TestEqual(TEXT("failed calls moved nothing"), OldOut->LinkedTo.Num(), 3);
	TestEqual(TEXT("failed calls linked nothing new"), NewOut->LinkedTo.Num(), 0);

	// dry run reports but moves nothing
	const FString Dry = UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, F.OldSrc->GetName(), TEXT("ReturnValue"), F.NewSrc->GetName(), TEXT("ReturnValue"), true);
	TestTrue(TEXT("dry run reports 3 links, 0 moved"), Dry.StartsWith(TEXT("dry_run=true links=3 moved=0")));
	TestEqual(TEXT("dry run: old source still has 3 links"), OldOut->LinkedTo.Num(), 3);

	// fail-once proof: MCP_RELINK_BREAK=1 skips the real call, so the checks below fail
	const bool bBreak = !FPlatformMisc::GetEnvironmentVariable(TEXT("MCP_RELINK_BREAK")).IsEmpty();
	FString Real;
	if (!bBreak) { Real = UMCPEditorToolsToolset::RelinkNodeOutputs(Path, G, F.OldSrc->GetName(), TEXT("ReturnValue"), F.NewSrc->GetName(), TEXT("ReturnValue"), false); }
	TestTrue(TEXT("real call reports 3 links, 3 moved"), Real.StartsWith(TEXT("dry_run=false links=3 moved=3")));
	// the compile in the tool can rebuild nodes: look the pins up again
	UEdGraphPin* OldAfter = F.OldSrc->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue);
	UEdGraphPin* NewAfter = F.NewSrc->FindPinChecked(UEdGraphSchema_K2::PN_ReturnValue);
	TestEqual(TEXT("old source has no links left"), OldAfter->LinkedTo.Num(), 0);
	TestEqual(TEXT("new source feeds all 3 consumers"), NewAfter->LinkedTo.Num(), 3);
	for (int32 i = 0; i < 3; ++i)
	{
		UEdGraphPin* In = F.Print[i]->FindPinChecked(TEXT("InString"));
		TestTrue(*FString::Printf(TEXT("print %d now reads the new source"), i), In->LinkedTo.Num() == 1 && In->LinkedTo[0]->GetOwningNode() == F.NewSrc);
	}

	MCPTestUtils::Cleanup(F.BP);
	if (HasAnyErrors()) { return false; }
	AddInfo(TEXT("PASS all checks passed"));
	return true;
}

bool FMCPListNodesByTypeTest::RunTest(const FString& Parameters)
{
	FRelinkFixture F;
	if (!TestTrue(TEXT("fixture built"), F.Build(TEXT("BP_Temp_ListNodes")))) { return false; }
	const FString Path = MCPTestUtils::PathOf(F.BP);
	const FString G = F.Graph->GetName();

	TestTrue(TEXT("empty filter is an error"), UMCPEditorToolsToolset::ListNodesByType(Path, G, TEXT("")).StartsWith(TEXT("ERROR")));
	TestTrue(TEXT("unknown graph is an error"), UMCPEditorToolsToolset::ListNodesByType(Path, TEXT("NoGraph"), TEXT("Print")).StartsWith(TEXT("ERROR")));
	TestTrue(TEXT("no match is matches=0, not an error"), UMCPEditorToolsToolset::ListNodesByType(Path, G, TEXT("NoSuchThing_xyz")).StartsWith(TEXT("matches=0")));

	// fail-once proof: MCP_LISTBYTYPE_BREAK=1 skips the real calls
	const bool bBreak = !FPlatformMisc::GetEnvironmentVariable(TEXT("MCP_LISTBYTYPE_BREAK")).IsEmpty();
	FString Prints, Concats, AllGraphs;
	if (!bBreak)
	{
		Prints = UMCPEditorToolsToolset::ListNodesByType(Path, G, TEXT("PrintString"));
		Concats = UMCPEditorToolsToolset::ListNodesByType(Path, G, TEXT("Concat"));
		AllGraphs = UMCPEditorToolsToolset::ListNodesByType(Path, TEXT("*"), TEXT("Concat"));
	}
	TestTrue(TEXT("3 print nodes match 'PrintString'"), Prints.StartsWith(TEXT("matches=3")));
	TestTrue(TEXT("2 concat nodes match 'Concat'"), Concats.StartsWith(TEXT("matches=2")));
	TestTrue(TEXT("'*' searches all graphs"), AllGraphs.StartsWith(TEXT("matches=2")));
	for (int32 i = 0; i < 3; ++i)
	{
		TestTrue(*FString::Printf(TEXT("print %d is listed with its source as 'in InString <- old.ReturnValue'"), i),
			Prints.Contains(F.Print[i]->GetName()) && Prints.Contains(FString::Printf(TEXT("in InString <- %s.ReturnValue"), *F.OldSrc->GetName())));
	}
	TestTrue(TEXT("the old source lists its 3 consumers as 'out ReturnValue -> print.InString'"),
		Concats.Contains(FString::Printf(TEXT("out ReturnValue -> %s.InString"), *F.Print[0]->GetName())) && Concats.Contains(FString::Printf(TEXT("out ReturnValue -> %s.InString"), *F.Print[2]->GetName())));

	MCPTestUtils::Cleanup(F.BP);
	if (HasAnyErrors()) { return false; }
	AddInfo(TEXT("PASS all checks passed"));
	return true;
}
