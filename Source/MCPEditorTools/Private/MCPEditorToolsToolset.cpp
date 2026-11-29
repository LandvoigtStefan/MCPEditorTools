#include "MCPEditorToolsToolset.h"
#include "MCPToolUtils.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "EdGraphNode_Comment.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Event.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_CallFunction.h"
#include "K2Node_Variable.h"
#include "EdGraphSchema_K2.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "PackageTools.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "Modules/ModuleManager.h"

FString UMCPEditorToolsToolset::Ping()
{
	return TEXT("pong (MCPEditorTools 0.1)");
}

static FString DescribeReplication(uint32 Flags)
{
	const TCHAR* Mode = TEXT("NotReplicated");
	if (Flags & FUNC_NetServer) { Mode = TEXT("Server"); }
	else if (Flags & FUNC_NetClient) { Mode = TEXT("Client"); }
	else if (Flags & FUNC_NetMulticast) { Mode = TEXT("Multicast"); }
	const bool bReliable = (Flags & FUNC_NetReliable) != 0;
	return FString::Printf(TEXT("mode=%s reliable=%s"), Mode, bReliable ? TEXT("true") : TEXT("false"));
}

FString UMCPEditorToolsToolset::GetEventReplication(const FString& BlueprintPath, const FString& EventName)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UK2Node_CustomEvent* Ev = MCPToolUtils::FindCustomEvent(BP, EventName);
	if (!Ev) { return MCPToolUtils::Error(FString::Printf(TEXT("custom event '%s' not found in %s"), *EventName, *BlueprintPath)); }
	return DescribeReplication(Ev->FunctionFlags);
}

FString UMCPEditorToolsToolset::ReloadOrDiscardAsset(const TArray<FString>& AssetPaths, bool bDryRun)
{
	TArray<FString> Lines;
	TArray<UPackage*> ToReload;
	int32 DirtyCount = 0;
	TArray<FString> DirtyPaths;
	for (const FString& Path : AssetPaths)
	{
		UPackage* Package = FindPackage(nullptr, *Path);
		if (!Package) { Lines.Add(Path + TEXT(" | not loaded, skipped")); continue; }
		if (!Package->IsDirty()) { Lines.Add(Path + TEXT(" | clean, skipped")); continue; }
		if (!FPackageName::DoesPackageExist(Path)) { Lines.Add(Path + TEXT(" | dirty but NOT on disk (new asset), skipped")); continue; }
		++DirtyCount;
		DirtyPaths.Add(Path);
		ToReload.Add(Package);
		Lines.Add(Path + (bDryRun ? TEXT(" | dirty, would reload") : TEXT(" | dirty, reloading")));
	}

	int32 Reloaded = 0;
	if (!bDryRun && ToReload.Num() > 0)
	{
		FText ErrorMessage;
		const bool bOk = UPackageTools::ReloadPackages(ToReload, ErrorMessage, EReloadPackagesInteractionMode::AssumePositive);
		if (!bOk) { Lines.Add(TEXT("reload reported a problem: ") + ErrorMessage.ToString()); }
		for (const FString& Path : AssetPaths)
		{
			UPackage* Package = FindPackage(nullptr, *Path);
			// After a reload the old package may be replaced; the asset counts as reloaded when it is loaded again and clean.
			if (!Package) { Package = LoadPackage(nullptr, *Path, LOAD_None); }
			if (Package && !Package->IsDirty() && DirtyPaths.Contains(Path)) { ++Reloaded; }
			else if (Package && Package->IsDirty()) { Lines.Add(Path + TEXT(" | STILL DIRTY after reload")); }
		}
	}
	return FString::Printf(TEXT("dry_run=%s dirty=%d reloaded=%d\n%s"), bDryRun ? TEXT("true") : TEXT("false"), DirtyCount, Reloaded, *FString::Join(Lines, TEXT("\n")));
}

FString UMCPEditorToolsToolset::ListCustomEvents(const FString& Path)
{
	TArray<FString> BlueprintPaths;
	FAssetRegistryModule& ARM = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry");
	TArray<FAssetData> Assets;
	ARM.Get().GetAssetsByPath(FName(*Path), Assets, true);
	for (const FAssetData& A : Assets)
	{
		if (A.IsInstanceOf(UBlueprint::StaticClass())) { BlueprintPaths.Add(A.PackageName.ToString()); }
	}
	if (BlueprintPaths.Num() == 0) { BlueprintPaths.Add(Path); }

	TArray<FString> Lines;
	for (const FString& BPPath : BlueprintPaths)
	{
		FString Err;
		UBlueprint* BP = MCPToolUtils::LoadBlueprint(BPPath, Err);
		if (!BP)
		{
			if (BlueprintPaths.Num() == 1) { return Err; }
			continue;
		}
		TArray<UEdGraph*> Graphs;
		BP->GetAllGraphs(Graphs);
		for (UEdGraph* Graph : Graphs)
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (UK2Node_CustomEvent* Ev = Cast<UK2Node_CustomEvent>(Node))
				{
					Lines.Add(FString::Printf(TEXT("%s | %s | %s"), *BPPath, *Ev->CustomFunctionName.ToString(), *DescribeReplication(Ev->FunctionFlags)));
				}
			}
		}
	}
	return FString::Printf(TEXT("blueprints=%d events=%d\n%s"), BlueprintPaths.Num(), Lines.Num(), *FString::Join(Lines, TEXT("\n")));
}

FString UMCPEditorToolsToolset::FindUnconnectedNodes(const FString& BlueprintPath, const FString& GraphName, bool bDryRun)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	TArray<UEdGraph*> Graphs;
	if (GraphName == TEXT("*"))
	{
		BP->GetAllGraphs(Graphs);
	}
	else if (UEdGraph* Found = MCPToolUtils::FindGraph(BP, GraphName))
	{
		Graphs.Add(Found);
	}
	else
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("graph '%s' not found in %s"), *GraphName, *BlueprintPath));
	}

	TArray<UEdGraphNode*> ToRemove;
	TArray<FString> Lines;
	for (UEdGraph* Graph : Graphs)
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node || Cast<UEdGraphNode_Comment>(Node) || Cast<UK2Node_FunctionEntry>(Node) || Cast<UK2Node_FunctionResult>(Node)) { continue; }
		bool bAnyLink = false;
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->LinkedTo.Num() > 0) { bAnyLink = true; break; }
		}
		if (bAnyLink) { continue; }
		const bool bIsEvent = Cast<UK2Node_Event>(Node) != nullptr;
		Lines.Add(FString::Printf(TEXT("%s | %s | %s | %s | %d,%d%s"), *Graph->GetName(), *Node->GetName(), *Node->GetClass()->GetName(),
			*Node->GetNodeTitle(ENodeTitleType::ListView).ToString().Replace(TEXT("\n"), TEXT(" ")), Node->NodePosX, Node->NodePosY,
			bIsEvent ? TEXT(" [event, kept]") : TEXT("")));
		if (!bIsEvent) { ToRemove.Add(Node); }
	}

	int32 Removed = 0;
	if (!bDryRun && ToRemove.Num() > 0)
	{
		for (UEdGraphNode* Node : ToRemove)
		{
			FBlueprintEditorUtils::RemoveNode(BP, Node, true);
			++Removed;
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
		FKismetEditorUtilities::CompileBlueprint(BP);
	}
	return FString::Printf(TEXT("dry_run=%s candidates=%d removed=%d\n%s"), bDryRun ? TEXT("true") : TEXT("false"), ToRemove.Num(), Removed, *FString::Join(Lines, TEXT("\n")));
}

FString UMCPEditorToolsToolset::FindDeadNodes(const FString& BlueprintPath, const FString& GraphName, bool bDryRun)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	TArray<UEdGraph*> Graphs;
	if (GraphName == TEXT("*")) { BP->GetAllGraphs(Graphs); }
	else if (UEdGraph* Found = MCPToolUtils::FindGraph(BP, GraphName)) { Graphs.Add(Found); }
	else { return MCPToolUtils::Error(FString::Printf(TEXT("graph '%s' not found in %s"), *GraphName, *BlueprintPath)); }

	TArray<FString> Lines;
	TArray<TPair<UEdGraph*, UEdGraphNode*>> ToRemove;
	for (UEdGraph* Graph : Graphs)
	{
		TSet<UEdGraphNode*> Live;
		TArray<UEdGraphNode*> Stack;
		auto MarkLive = [&](UEdGraphNode* N) { if (N && !Live.Contains(N)) { Live.Add(N); Stack.Add(N); } };
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Cast<UK2Node_Event>(Node) || Cast<UK2Node_FunctionEntry>(Node) || Cast<UK2Node_FunctionResult>(Node)) { MarkLive(Node); }
		}
		while (Stack.Num() > 0)
		{
			UEdGraphNode* N = Stack.Pop();
			for (UEdGraphPin* Pin : N->Pins)
			{
				if (!Pin) { continue; }
				const bool bExec = Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
				if (bExec && Pin->Direction == EGPD_Output)
				{
					for (UEdGraphPin* L : Pin->LinkedTo) { MarkLive(L->GetOwningNode()); } // execution flow forward
				}
				else if (!bExec && Pin->Direction == EGPD_Input)
				{
					for (UEdGraphPin* L : Pin->LinkedTo) { MarkLive(L->GetOwningNode()); } // data sources of a live node
				}
			}
		}
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || Live.Contains(Node) || Cast<UEdGraphNode_Comment>(Node)) { continue; }
			Lines.Add(FString::Printf(TEXT("%s | %s | %s | %s | %d,%d"), *Graph->GetName(), *Node->GetName(), *Node->GetClass()->GetName(),
				*Node->GetNodeTitle(ENodeTitleType::ListView).ToString().Replace(TEXT("\n"), TEXT(" ")), Node->NodePosX, Node->NodePosY));
			ToRemove.Add(TPair<UEdGraph*, UEdGraphNode*>(Graph, Node));
		}
	}

	int32 Removed = 0;
	if (!bDryRun && ToRemove.Num() > 0)
	{
		for (const TPair<UEdGraph*, UEdGraphNode*>& Pair : ToRemove)
		{
			FBlueprintEditorUtils::RemoveNode(BP, Pair.Value, true);
			++Removed;
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
		FKismetEditorUtilities::CompileBlueprint(BP);
	}
	return FString::Printf(TEXT("dry_run=%s dead=%d removed=%d\n%s"), bDryRun ? TEXT("true") : TEXT("false"), ToRemove.Num(), Removed, *FString::Join(Lines, TEXT("\n")));
}

FString UMCPEditorToolsToolset::SetEventReplication(const FString& BlueprintPath, const FString& EventName, const FString& Mode, bool bReliable)
{
	uint32 NewFlags = 0;
	if (Mode.Equals(TEXT("Server"), ESearchCase::IgnoreCase)) { NewFlags = FUNC_Net | FUNC_NetServer; }
	else if (Mode.Equals(TEXT("Client"), ESearchCase::IgnoreCase)) { NewFlags = FUNC_Net | FUNC_NetClient; }
	else if (Mode.Equals(TEXT("Multicast"), ESearchCase::IgnoreCase)) { NewFlags = FUNC_Net | FUNC_NetMulticast; }
	else if (!Mode.Equals(TEXT("NotReplicated"), ESearchCase::IgnoreCase))
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("unknown mode '%s' (use NotReplicated, Server, Client or Multicast)"), *Mode));
	}
	if (NewFlags != 0 && bReliable) { NewFlags |= FUNC_NetReliable; }

	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UK2Node_CustomEvent* Ev = MCPToolUtils::FindCustomEvent(BP, EventName);
	if (!Ev) { return MCPToolUtils::Error(FString::Printf(TEXT("custom event '%s' not found in %s"), *EventName, *BlueprintPath)); }

	const uint32 NetMask = FUNC_Net | FUNC_NetServer | FUNC_NetClient | FUNC_NetMulticast | FUNC_NetReliable | FUNC_NetRequest | FUNC_NetResponse | FUNC_NetValidate;
	Ev->Modify();
	Ev->FunctionFlags = (Ev->FunctionFlags & ~NetMask) | NewFlags;
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK %s (asset not saved)"), *DescribeReplication(Ev->FunctionFlags));
}

/** Turns a type word into a pin type. Words: bool, int, float, byte, string, name, text, Vector, Rotator, Transform; a path starting with "/" is an object class, a struct (/Script/CoreUObject.LinearColor) or an enum (/Game/.../E_Name). On failure returns an "ERROR: ..." string, on success an empty string. */
static FString ParsePinType(const FString& TypeName, FEdGraphPinType& PinType)
{
	if (TypeName.Equals(TEXT("bool"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Boolean; }
	else if (TypeName.Equals(TEXT("int"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Int; }
	else if (TypeName.Equals(TEXT("float"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Real; PinType.PinSubCategory = UEdGraphSchema_K2::PC_Double; }
	else if (TypeName.Equals(TEXT("byte"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Byte; }
	else if (TypeName.Equals(TEXT("string"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_String; }
	else if (TypeName.Equals(TEXT("name"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Name; }
	else if (TypeName.Equals(TEXT("text"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Text; }
	else if (TypeName.Equals(TEXT("Vector"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Struct; PinType.PinSubCategoryObject = TBaseStructure<FVector>::Get(); }
	else if (TypeName.Equals(TEXT("Rotator"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Struct; PinType.PinSubCategoryObject = TBaseStructure<FRotator>::Get(); }
	else if (TypeName.Equals(TEXT("Transform"), ESearchCase::IgnoreCase)) { PinType.PinCategory = UEdGraphSchema_K2::PC_Struct; PinType.PinSubCategoryObject = TBaseStructure<FTransform>::Get(); }
	else if (TypeName.StartsWith(TEXT("/")))
	{
		if (UClass* Class = LoadObject<UClass>(nullptr, *TypeName))
		{
			PinType.PinCategory = UEdGraphSchema_K2::PC_Object;
			PinType.PinSubCategoryObject = Class;
		}
		else if (UScriptStruct* Struct = LoadObject<UScriptStruct>(nullptr, *TypeName))
		{
			PinType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			PinType.PinSubCategoryObject = Struct;
		}
		else if (UEnum* Enum = LoadObject<UEnum>(nullptr, *TypeName))
		{
			PinType.PinCategory = UEdGraphSchema_K2::PC_Byte;
			PinType.PinSubCategoryObject = Enum;
		}
		else
		{
			return MCPToolUtils::Error(FString::Printf(TEXT("class, struct or enum '%s' not found"), *TypeName));
		}
	}
	else
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("unknown type '%s' (use bool, int, float, byte, string, name, text, Vector, Rotator, Transform or a class/struct/enum path)"), *TypeName));
	}
	return FString();
}

FString UMCPEditorToolsToolset::AddEventParameter(const FString& BlueprintPath, const FString& EventName, const FString& ParamName, const FString& TypeName)
{
	if (ParamName.IsEmpty()) { return MCPToolUtils::Error(TEXT("ParamName is empty")); }
	FEdGraphPinType PinType;
	const FString TypeError = ParsePinType(TypeName, PinType);
	if (!TypeError.IsEmpty()) { return TypeError; }

	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UK2Node_CustomEvent* Ev = MCPToolUtils::FindCustomEvent(BP, EventName);
	if (!Ev) { return MCPToolUtils::Error(FString::Printf(TEXT("custom event '%s' not found in %s"), *EventName, *BlueprintPath)); }
	if (Ev->UserDefinedPinExists(FName(*ParamName))) { return MCPToolUtils::Error(FString::Printf(TEXT("event '%s' already has a parameter '%s'"), *EventName, *ParamName)); }

	Ev->Modify();
	Ev->CreateUserDefinedPin(FName(*ParamName), PinType, EGPD_Output, false);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK added %s (%s); event now has %d parameters (asset not saved)"), *ParamName, *TypeName, Ev->UserDefinedPins.Num());
}

static UEdGraphNode* FindNodeByName(UEdGraph* Graph, const FString& NodeName)
{
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (Node && Node->GetName().Equals(NodeName, ESearchCase::IgnoreCase)) { return Node; }
	}
	return nullptr;
}

static UEdGraphPin* FindPinByName(UEdGraphNode* Node, const FString& PinName, EEdGraphPinDirection Dir)
{
	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin->Direction == Dir && !Pin->bHidden && Pin->PinName.ToString().Equals(PinName, ESearchCase::IgnoreCase)) { return Pin; }
	}
	return nullptr;
}

static FString ListPins(UEdGraphNode* Node, EEdGraphPinDirection Dir)
{
	TArray<FString> Names;
	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin->Direction == Dir && !Pin->bHidden) { Names.Add(Pin->PinName.ToString()); }
	}
	return FString::Join(Names, TEXT(", "));
}

FString UMCPEditorToolsToolset::ConnectPins(const FString& BlueprintPath, const FString& GraphName, const FString& FromNode, const FString& FromPin, const FString& ToNode, const FString& ToPin)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UEdGraph* Graph = MCPToolUtils::FindGraph(BP, GraphName);
	if (!Graph) { return MCPToolUtils::Error(FString::Printf(TEXT("graph '%s' not found in %s"), *GraphName, *BlueprintPath)); }

	UEdGraphNode* A = FindNodeByName(Graph, FromNode);
	if (!A) { return MCPToolUtils::Error(FString::Printf(TEXT("node '%s' not found in graph %s"), *FromNode, *GraphName)); }
	UEdGraphNode* B = FindNodeByName(Graph, ToNode);
	if (!B) { return MCPToolUtils::Error(FString::Printf(TEXT("node '%s' not found in graph %s"), *ToNode, *GraphName)); }
	UEdGraphPin* PinA = FindPinByName(A, FromPin, EGPD_Output);
	if (!PinA) { return MCPToolUtils::Error(FString::Printf(TEXT("output pin '%s' not found on %s. Output pins: %s"), *FromPin, *FromNode, *ListPins(A, EGPD_Output))); }
	UEdGraphPin* PinB = FindPinByName(B, ToPin, EGPD_Input);
	if (!PinB) { return MCPToolUtils::Error(FString::Printf(TEXT("input pin '%s' not found on %s. Input pins: %s"), *ToPin, *ToNode, *ListPins(B, EGPD_Input))); }

	const UEdGraphSchema* Schema = Graph->GetSchema();
	const FPinConnectionResponse Response = Schema->CanCreateConnection(PinA, PinB);
	if (Response.Response == CONNECT_RESPONSE_DISALLOW)
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("schema refuses %s.%s -> %s.%s: %s"), *FromNode, *FromPin, *ToNode, *ToPin, *Response.Message.ToString()));
	}
	if (!Schema->TryCreateConnection(PinA, PinB))
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("connection %s.%s -> %s.%s could not be created"), *FromNode, *FromPin, *ToNode, *ToPin));
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	return FString::Printf(TEXT("OK connected %s.%s -> %s.%s (asset not saved)"), *FromNode, *FromPin, *ToNode, *ToPin);
}

FString UMCPEditorToolsToolset::RelinkNodeOutputs(const FString& BlueprintPath, const FString& GraphName, const FString& FromNode, const FString& FromPin, const FString& ToNode, const FString& ToPin, bool bDryRun)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UEdGraph* Graph = MCPToolUtils::FindGraph(BP, GraphName);
	if (!Graph) { return MCPToolUtils::Error(FString::Printf(TEXT("graph '%s' not found in %s"), *GraphName, *BlueprintPath)); }
	UEdGraphNode* A = FindNodeByName(Graph, FromNode);
	if (!A) { return MCPToolUtils::Error(FString::Printf(TEXT("node '%s' not found in graph %s"), *FromNode, *GraphName)); }
	UEdGraphNode* B = FindNodeByName(Graph, ToNode);
	if (!B) { return MCPToolUtils::Error(FString::Printf(TEXT("node '%s' not found in graph %s"), *ToNode, *GraphName)); }
	UEdGraphPin* PinA = FindPinByName(A, FromPin, EGPD_Output);
	if (!PinA) { return MCPToolUtils::Error(FString::Printf(TEXT("output pin '%s' not found on %s. Output pins: %s"), *FromPin, *FromNode, *ListPins(A, EGPD_Output))); }
	UEdGraphPin* PinB = FindPinByName(B, ToPin, EGPD_Output);
	if (!PinB) { return MCPToolUtils::Error(FString::Printf(TEXT("output pin '%s' not found on %s. Output pins: %s"), *ToPin, *ToNode, *ListPins(B, EGPD_Output))); }
	if (PinA == PinB) { return MCPToolUtils::Error(TEXT("source and target pin are the same pin")); }

	const UEdGraphSchema* Schema = Graph->GetSchema();
	const TArray<UEdGraphPin*> Consumers = PinA->LinkedTo; // copy: the links change while we move
	TArray<FString> Lines, Refused;
	for (UEdGraphPin* Consumer : Consumers)
	{
		const FString Name = FString::Printf(TEXT("%s.%s"), *Consumer->GetOwningNode()->GetName(), *Consumer->PinName.ToString());
		Lines.Add(Name);
		if (Consumer->GetOwningNode() == B) { Refused.Add(Name + TEXT(" (belongs to the target node itself)")); continue; }
		const FPinConnectionResponse Response = Schema->CanCreateConnection(PinB, Consumer);
		if (Response.Response == CONNECT_RESPONSE_DISALLOW) { Refused.Add(Name + TEXT(" (") + Response.Message.ToString() + TEXT(")")); }
	}
	if (Refused.Num() > 0)
	{
		return MCPToolUtils::Error(FString::Printf(TEXT("nothing moved, the schema refuses %d of %d consumers: %s"), Refused.Num(), Consumers.Num(), *FString::Join(Refused, TEXT("; "))));
	}

	int32 Moved = 0;
	if (!bDryRun && Consumers.Num() > 0)
	{
		for (UEdGraphPin* Consumer : Consumers)
		{
			PinA->BreakLinkTo(Consumer);
			if (Schema->TryCreateConnection(PinB, Consumer)) { ++Moved; }
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		FKismetEditorUtilities::CompileBlueprint(BP);
	}
	return FString::Printf(TEXT("dry_run=%s links=%d moved=%d\n%s"), bDryRun ? TEXT("true") : TEXT("false"), Consumers.Num(), Moved, *FString::Join(Lines, TEXT("\n")));
}

static bool NodeMatchesFilter(UEdGraphNode* Node, const FString& Filter, FString& OutTitle)
{
	OutTitle = Node->GetNodeTitle(ENodeTitleType::ListView).ToString().Replace(TEXT("\n"), TEXT(" "));
	if (OutTitle.Contains(Filter, ESearchCase::IgnoreCase) || OutTitle.Replace(TEXT(" "), TEXT("")).Contains(Filter, ESearchCase::IgnoreCase)) { return true; }
	if (Node->GetClass()->GetName().Contains(Filter, ESearchCase::IgnoreCase)) { return true; }
	if (const UK2Node_CallFunction* Call = Cast<UK2Node_CallFunction>(Node))
	{
		if (Call->FunctionReference.GetMemberName().ToString().Contains(Filter, ESearchCase::IgnoreCase)) { return true; }
	}
	if (const UK2Node_Variable* Var = Cast<UK2Node_Variable>(Node))
	{
		if (Var->GetVarName().ToString().Contains(Filter, ESearchCase::IgnoreCase)) { return true; }
	}
	return false;
}

FString UMCPEditorToolsToolset::ListNodesByType(const FString& BlueprintPath, const FString& GraphName, const FString& Filter)
{
	if (Filter.IsEmpty()) { return MCPToolUtils::Error(TEXT("Filter is empty")); }
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	TArray<UEdGraph*> Graphs;
	if (GraphName == TEXT("*")) { MCPToolUtils::GetAllGraphs(BP, Graphs); }
	else if (UEdGraph* G = MCPToolUtils::FindGraph(BP, GraphName)) { Graphs.Add(G); }
	else { return MCPToolUtils::Error(FString::Printf(TEXT("graph '%s' not found in %s"), *GraphName, *BlueprintPath)); }

	int32 Matches = 0;
	FString Body;
	for (UEdGraph* Graph : Graphs)
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			FString Title;
			if (!Node || !NodeMatchesFilter(Node, Filter, Title)) { continue; }
			++Matches;
			Body += FString::Printf(TEXT("%s | %s | %s | %s | %d,%d\n"), *Graph->GetName(), *Node->GetName(), *Node->GetClass()->GetName(), *Title, Node->NodePosX, Node->NodePosY);
			for (UEdGraphPin* Pin : Node->Pins)
			{
				for (UEdGraphPin* Other : Pin->LinkedTo)
				{
					const bool bOut = Pin->Direction == EGPD_Output;
					Body += FString::Printf(TEXT("  %s %s %s %s.%s\n"), bOut ? TEXT("out") : TEXT("in"), *Pin->PinName.ToString(), bOut ? TEXT("->") : TEXT("<-"), *Other->GetOwningNode()->GetName(), *Other->PinName.ToString());
				}
			}
		}
	}
	return FString::Printf(TEXT("matches=%d\n%s"), Matches, *Body);
}

FString UMCPEditorToolsToolset::SetFunctionPure(const FString& BlueprintPath, const FString& FunctionName, bool bPure)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UEdGraph* Graph = nullptr;
	for (UEdGraph* G : BP->FunctionGraphs)
	{
		if (G && G->GetName().Equals(FunctionName, ESearchCase::IgnoreCase)) { Graph = G; break; }
	}
	if (!Graph) { return MCPToolUtils::Error(FString::Printf(TEXT("function '%s' not found in %s"), *FunctionName, *BlueprintPath)); }

	UK2Node_FunctionEntry* Entry = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		Entry = Cast<UK2Node_FunctionEntry>(Node);
		if (Entry) { break; }
	}
	if (!Entry) { return MCPToolUtils::Error(TEXT("function has no entry node")); }

	if (bPure)
	{
		if (UEdGraphPin* Then = Entry->FindPin(UEdGraphSchema_K2::PN_Then))
		{
			// Round 3c (2026-11-29): the plain entry -> return link is KEPT and allowed (without it the return value is 0); only other exec nodes are refused
				for (const UEdGraphPin* Linked : Then->LinkedTo)
			{
				if (Linked && !Cast<UK2Node_FunctionResult>(Linked->GetOwningNode()))
				{
					return MCPToolUtils::Error(TEXT("function still has execution flow (entry 'then' is linked to an exec node other than the return node). A pure function can only have data nodes: rewire first"));
				}
			}
		}
		Entry->Modify();
		Entry->AddExtraFlags(FUNC_BlueprintPure | FUNC_BlueprintCallable);
	}
	else
	{
		Entry->Modify();
		Entry->ClearExtraFlags(FUNC_BlueprintPure);
		Entry->AddExtraFlags(FUNC_BlueprintCallable);
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	const bool bNow = Entry->HasAnyExtraFlags(FUNC_BlueprintPure);
	return FString::Printf(TEXT("OK pure=%s (asset not saved)"), bNow ? TEXT("true") : TEXT("false"));
}

/** Parses "Name:Type;Name:Type" into pins. Returns an "ERROR: ..." string on failure, empty on success. */
static FString ParseParamList(const FString& Spec, TArray<TPair<FName, FEdGraphPinType>>& Out)
{
	TArray<FString> Items;
	Spec.ParseIntoArray(Items, TEXT(";"), true);
	for (FString Item : Items)
	{
		Item.TrimStartAndEndInline();
		FString Name, Type;
		if (!Item.Split(TEXT(":"), &Name, &Type)) { return MCPToolUtils::Error(FString::Printf(TEXT("'%s' is not Name:Type"), *Item)); }
		Name.TrimStartAndEndInline();
		Type.TrimStartAndEndInline();
		if (Name.IsEmpty()) { return MCPToolUtils::Error(FString::Printf(TEXT("empty parameter name in '%s'"), *Item)); }
		FEdGraphPinType PinType;
		const FString TypeError = ParsePinType(Type, PinType);
		if (!TypeError.IsEmpty()) { return TypeError; }
		Out.Add(TPair<FName, FEdGraphPinType>(FName(*Name), PinType));
	}
	return FString();
}

FString UMCPEditorToolsToolset::AddInterfaceFunction(const FString& InterfacePath, const FString& FunctionName, const FString& Inputs, const FString& Outputs)
{
	if (FunctionName.IsEmpty()) { return MCPToolUtils::Error(TEXT("FunctionName is empty")); }
	TArray<TPair<FName, FEdGraphPinType>> InPins, OutPins;
	FString ParseError = ParseParamList(Inputs, InPins);
	if (!ParseError.IsEmpty()) { return ParseError; }
	ParseError = ParseParamList(Outputs, OutPins);
	if (!ParseError.IsEmpty()) { return ParseError; }

	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(InterfacePath, Err);
	if (!BP) { return Err; }
	if (BP->BlueprintType != BPTYPE_Interface) { return MCPToolUtils::Error(FString::Printf(TEXT("%s is not a Blueprint Interface"), *InterfacePath)); }
	for (UEdGraph* Existing : BP->FunctionGraphs)
	{
		if (Existing && Existing->GetFName().ToString().Equals(FunctionName, ESearchCase::IgnoreCase)) { return MCPToolUtils::Error(FString::Printf(TEXT("%s already has a function '%s'"), *InterfacePath, *FunctionName)); }
	}

	UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, FName(*FunctionName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
	FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Graph, true, nullptr);
	UK2Node_FunctionEntry* Entry = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		Entry = Cast<UK2Node_FunctionEntry>(Node);
		if (Entry) { break; }
	}
	if (!Entry) { return MCPToolUtils::Error(TEXT("function entry node was not created")); }

	for (const TPair<FName, FEdGraphPinType>& P : InPins) { Entry->CreateUserDefinedPin(P.Key, P.Value, EGPD_Output, false); }
	if (OutPins.Num() > 0)
	{
		UK2Node_FunctionResult* Result = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry);
		for (const TPair<FName, FEdGraphPinType>& P : OutPins) { Result->CreateUserDefinedPin(P.Key, P.Value, EGPD_Input, false); }
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK added %s (%d inputs, %d outputs) (asset not saved; run ConformInterfaces on every Blueprint that implements this interface)"), *FunctionName, InPins.Num(), OutPins.Num());
}

FString UMCPEditorToolsToolset::ConformInterfaces(const FString& BlueprintPath)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	// graphs that implement interface functions live inside ImplementedInterfaces[].Graphs, not in FunctionGraphs
	TSet<FName> Before;
	for (const FBPInterfaceDescription& Desc : BP->ImplementedInterfaces) { for (UEdGraph* G : Desc.Graphs) { if (G) { Before.Add(G->GetFName()); } } }
	FBlueprintEditorUtils::ConformImplementedInterfaces(BP);
	TArray<FString> Added;
	for (const FBPInterfaceDescription& Desc : BP->ImplementedInterfaces) { for (UEdGraph* G : Desc.Graphs) { if (G && !Before.Contains(G->GetFName())) { Added.Add(G->GetFName().ToString()); } } }
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK new function graphs: [%s]; interfaces: %d (asset not saved). Interface functions WITHOUT outputs become events: add those by hand."), *FString::Join(Added, TEXT(", ")), BP->ImplementedInterfaces.Num());
}

FString UMCPEditorToolsToolset::AddInterfaceToBlueprint(const FString& BlueprintPath, const FString& InterfacePath)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UBlueprint* Iface = MCPToolUtils::LoadBlueprint(InterfacePath, Err);
	if (!Iface) { return Err; }
	if (Iface->BlueprintType != BPTYPE_Interface) { return TEXT("ERROR: ") + InterfacePath + TEXT(" is not a Blueprint Interface"); }
	if (BP->BlueprintType == BPTYPE_Interface) { return TEXT("ERROR: ") + BlueprintPath + TEXT(" is itself an interface"); }
	if (!Iface->GeneratedClass) { return TEXT("ERROR: the interface has no generated class (compile it first)"); }
	for (const FBPInterfaceDescription& Desc : BP->ImplementedInterfaces)
	{
		if (Desc.Interface == Iface->GeneratedClass) { return TEXT("OK already implemented"); }
	}
	if (!FBlueprintEditorUtils::ImplementNewInterface(BP, Iface->GeneratedClass->GetClassPathName())) { return TEXT("ERROR: the engine refused to add the interface (wrong parent class?)"); }
	FBlueprintEditorUtils::ConformImplementedInterfaces(BP);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK added the interface; implemented interfaces now: %d (asset not saved). Interface functions WITHOUT outputs become events: add those by hand."), BP->ImplementedInterfaces.Num());
}

FString UMCPEditorToolsToolset::RemoveInterfaceFromBlueprint(const FString& BlueprintPath, const FString& InterfacePath)
{
	FString Err;
	UBlueprint* BP = MCPToolUtils::LoadBlueprint(BlueprintPath, Err);
	if (!BP) { return Err; }
	UBlueprint* Iface = MCPToolUtils::LoadBlueprint(InterfacePath, Err);
	if (!Iface) { return Err; }
	if (Iface->BlueprintType != BPTYPE_Interface) { return TEXT("ERROR: ") + InterfacePath + TEXT(" is not a Blueprint Interface"); }
	if (!Iface->GeneratedClass) { return TEXT("ERROR: the interface has no generated class (compile it first)"); }
	bool bFound = false;
	for (const FBPInterfaceDescription& Desc : BP->ImplementedInterfaces)
	{
		if (Desc.Interface == Iface->GeneratedClass) { bFound = true; break; }
	}
	if (!bFound) { return TEXT("OK not implemented directly by this Blueprint (nothing changes; an interface inherited from a parent stays)"); }
	FBlueprintEditorUtils::RemoveInterface(BP, Iface->GeneratedClass->GetClassPathName(), false);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	return FString::Printf(TEXT("OK removed the interface and its function graphs; implemented interfaces now: %d (asset not saved)"), BP->ImplementedInterfaces.Num());
}
