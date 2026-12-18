// The generic block registry and the one server-side tree validator. It knows property kinds and a closed
// rich-text schema, never a website: an app registers its own block types when it becomes ready.
#pragma once

#include "StudioCommon.h"
#include <memory>
#include <mutex>

namespace Studio
{

	enum class EPropertyKind
	{
		Text,
		Integer,
		Boolean,
		Enum,
		Asset,
		Url,
		RichText
	};

	struct FPropertyDef
	{
		std::string Name;
		EPropertyKind Kind = EPropertyKind::Text;
		int MinInt = 0, MaxInt = 0;
		size_t MinText = 0, MaxText = MostTextBytes;
		bool bNonBlank = false, bMultiLine = false;
		std::vector<std::string> Choices;
	};

	struct FSlotDef
	{
		std::string Name;
		std::vector<std::string> ChildTypes;
		size_t Min = 0;
		size_t Max = MostSlotChildren;
	};

	struct FBlockTypeDef
	{
		std::string Name;
		int Version = 1;
		std::vector<FPropertyDef> Props;
		std::vector<FSlotDef> Slots;
		std::vector<std::string> Surfaces;
	};

	inline FPropertyDef TextProp(std::string Name, size_t Min, size_t Max, bool bNonBlank = true, bool bMultiLine = false)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::Text;
		Definition.MinText = Min;
		Definition.MaxText = Max;
		Definition.bNonBlank = bNonBlank;
		Definition.bMultiLine = bMultiLine;
		return Definition;
	}

	inline FPropertyDef IntProp(std::string Name, int Min, int Max)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::Integer;
		Definition.MinInt = Min;
		Definition.MaxInt = Max;
		return Definition;
	}

	inline FPropertyDef BoolProp(std::string Name)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::Boolean;
		return Definition;
	}

	inline FPropertyDef EnumProp(std::string Name, std::vector<std::string> Choices)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::Enum;
		Definition.Choices = std::move(Choices);
		return Definition;
	}

	inline FPropertyDef AssetProp(std::string Name)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::Asset;
		return Definition;
	}

	inline FPropertyDef RichTextProp(std::string Name)
	{
		FPropertyDef Definition;
		Definition.Name = std::move(Name);
		Definition.Kind = EPropertyKind::RichText;
		return Definition;
	}

	inline FSlotDef SlotDef(std::string Name, std::vector<std::string> ChildTypes, size_t Min = 0, size_t Max = MostSlotChildren)
	{
		return FSlotDef{std::move(Name), std::move(ChildTypes), Min, Max};
	}

	inline bool ExactKeys(const FJson& Object, std::initializer_list<std::string_view> Allowed, std::string& Extra, std::string& Missing)
	{
		if (!Object.is_object())
		{
			Extra = "not an object";
			return false;
		}
		for (const auto& [Key, Value] : Object.items())
		{
			if (std::find(Allowed.begin(), Allowed.end(), std::string_view(Key)) == Allowed.end())
			{
				Extra = Key;
				return false;
			}
		}
		for (const std::string_view Key : Allowed)
		{
			if (!Object.contains(std::string(Key)))
			{
				Missing = std::string(Key);
				return false;
			}
		}
		return true;
	}

	inline bool OnlyKeys(const FJson& Object, std::initializer_list<std::string_view> Allowed, std::string& Extra)
	{
		if (!Object.is_object())
		{
			Extra = "not an object";
			return false;
		}
		for (const auto& [Key, Value] : Object.items())
		{
			if (std::find(Allowed.begin(), Allowed.end(), std::string_view(Key)) == Allowed.end())
			{
				Extra = Key;
				return false;
			}
		}
		return true;
	}

	inline FValidation CheckTextValue(const std::string& Text, size_t Min, size_t Max, bool bNonBlank, bool bMultiLine, const std::string& Path)
	{
		if (Text.size() < Min || Text.size() > Max)
		{
			return FValidation::Fail("text_length", Path, "the text has " + std::to_string(Text.size()) + " bytes; allowed is " + std::to_string(Min) + " to " + std::to_string(Max));
		}
		if (!IsCleanText(Text, bMultiLine))
		{
			return FValidation::Fail("text_characters", Path, "the text has control characters or is not valid UTF-8");
		}
		if (bNonBlank && IsBlank(Text))
		{
			return FValidation::Fail("text_empty", Path, "the text must not be blank");
		}
		return FValidation::Pass();
	}

	// Process-wide registry, declared as a service by the Studio app. Other installed apps register their types in
	// their ready hook; Studio's validator uses them without knowing any particular block family.
	// review: opus: apps register in their ready hook while other threads may be checking trees: a registration builds a
	// new list and swaps it in whole under the lock, and each check holds the list it started with to its end.
	class FBlockRegistry
	{
	public:
		using FTypes = std::vector<FBlockTypeDef>;

		void Register(const FBlockTypeDef& Definition)
		{
			const std::lock_guard Lock(Guard);
			auto Next = std::make_shared<FTypes>(*Types);
			const auto Same = std::find_if(Next->begin(), Next->end(), [&](const FBlockTypeDef& Existing)
			{ return Existing.Name == Definition.Name && Existing.Version == Definition.Version; });
			if (Same != Next->end())
			{
				*Same = Definition;
			}
			else
			{
				Next->push_back(Definition);
			}
			Types = std::move(Next);
		}

		// The types registered now: a list that no later registration changes.
		std::shared_ptr<const FTypes> All() const
		{
			const std::lock_guard Lock(Guard);
			return Types;
		}

		FValidation ValidateTree(const std::string& RootType, const FJson& Tree, const std::vector<st_id>& ApprovedAssets) const;

	private:
		mutable std::mutex Guard;
		std::shared_ptr<const FTypes> Types = std::make_shared<const FTypes>();
	};

	inline const FBlockTypeDef* FindBlockType(const FBlockRegistry::FTypes& Types, const std::string& Name, int Version)
	{
		const auto Found = std::find_if(Types.begin(), Types.end(), [&](const FBlockTypeDef& One)
		{ return One.Name == Name && One.Version == Version; });
		return Found == Types.end() ? nullptr : &*Found;
	}

	inline bool HasBlockName(const FBlockRegistry::FTypes& Types, const std::string& Name)
	{
		return std::any_of(Types.begin(), Types.end(), [&](const FBlockTypeDef& One)
		{ return One.Name == Name; });
	}

	struct FTreeChecker
	{
		const FBlockRegistry::FTypes& Types;
		const std::vector<st_id>& Assets;
		std::set<std::string> Ids;
		size_t Blocks = 0;
		size_t RichNodes = 0;

		FValidation CheckBlock(const FJson& Node, const std::string& Path, size_t Depth, const std::string& ExpectedType);
		FValidation CheckBlockIdentity(const FJson& Node, const std::string& Path, size_t Depth, const std::string& ExpectedType, const FBlockTypeDef*& OutDef);
		bool ExactBlockKeys(const FJson& Node, const FBlockTypeDef& Definition) const;
		FValidation CheckProps(const FJson& Props, const FBlockTypeDef& Definition, const std::string& Path);
		FValidation CheckSlots(const FJson& Node, const FBlockTypeDef& Definition, const std::string& Path, size_t Depth);
		FValidation CheckProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path);
		FValidation CheckTextProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path);
		FValidation CheckIntegerProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path);
		FValidation CheckEnumProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path);
		FValidation CheckAssetProperty(const FJson& Value, const std::string& Path);
		FValidation CheckRichDoc(const FJson& Doc, const std::string& Path);
		FValidation CheckRichNode(const FJson& Node, const std::string& Path, size_t Depth);
		FValidation CheckParagraphOrHeading(const FJson& Node, const std::string& Path, size_t Depth, bool bHeading);
		FValidation CheckList(const FJson& Node, const std::string& Path, size_t Depth, bool bOrdered);
		FValidation CheckRichChildren(const FJson& Node, const std::string& Path, size_t Depth, std::initializer_list<std::string_view> Allowed, size_t Min, size_t Max);
		FValidation CheckInlineList(const FJson& Node, const std::string& Path, size_t Depth);
		FValidation CheckInline(const FJson& Node, const std::string& Path, size_t Depth);
		FValidation CheckTextNode(const FJson& Node, const std::string& Path);
		FValidation CheckMarks(const FJson& Marks, const std::string& Path);
		FValidation CheckLinkMark(const FJson& Mark, const std::string& Path);
		FValidation CountRich(const std::string& Path);
	};

	// review: fable: the single server-side tree validator: envelope, registered types, closed props/slots,
	// rich-text schema, bounds, unique ids and site-approved asset references.
	inline FValidation FBlockRegistry::ValidateTree(const std::string& RootType, const FJson& Tree, const std::vector<st_id>& ApprovedAssets) const
	{
		if (!Tree.is_object())
		{
			return FValidation::Fail("invalid_tree", "tree", "the tree must be a JSON object");
		}
		std::string Extra, Missing;
		if (!ExactKeys(Tree, {"format", "formatVersion", "root"}, Extra, Missing))
		{
			return FValidation::Fail("invalid_tree", "tree", "the tree needs format, formatVersion and root only");
		}
		if (!Tree["format"].is_string() || Tree["format"].get<std::string>() != "strata.blocks")
		{
			return FValidation::Fail("unsupported_format", "tree.format", "the block format must be strata.blocks");
		}
		if (!IsWholeNumber(Tree["formatVersion"]) || Tree["formatVersion"].get<int64_t>() != 1)
		{
			return FValidation::Fail("unsupported_version", "tree.formatVersion", "formatVersion 1 is supported");
		}
		if (!Tree["root"].is_object())
		{
			return FValidation::Fail("invalid_tree", "root", "the tree needs a root block object");
		}
		if (DumpJson(Tree).size() > MostTreeBytes)
		{
			return FValidation::Fail("tree_too_large", "tree", "the tree is " + std::to_string(MostTreeBytes) + " bytes at the most");
		}
		const std::shared_ptr<const FTypes> Held = All();
		FTreeChecker Checker{*Held, ApprovedAssets};
		return Checker.CheckBlock(Tree["root"], "root", 1, RootType);
	}

	inline FValidation FTreeChecker::CountRich(const std::string& Path)
	{
		if (++RichNodes > MostRichTextNodes)
		{
			return FValidation::Fail("too_many_rich_nodes", Path, "the page has more than " + std::to_string(MostRichTextNodes) + " rich-text nodes");
		}
		return FValidation::Pass();
	}

	inline bool FTreeChecker::ExactBlockKeys(const FJson& Node, const FBlockTypeDef& Definition) const
	{
		const bool bSlots = !Definition.Slots.empty();
		for (const auto& [Key, Value] : Node.items())
		{
			if (Key != "id" && Key != "type" && Key != "version" && Key != "props" && Key != "slots")
			{
				return false;
			}
			if (Key == "slots" && !bSlots)
			{
				return false;
			}
		}
		return !bSlots || Node.contains("slots");
	}

	// review: fable: identity and registration gate before any property or child is accepted.
	inline FValidation FTreeChecker::CheckBlockIdentity(const FJson& Node, const std::string& Path, size_t Depth, const std::string& ExpectedType, const FBlockTypeDef*& OutDef)
	{
		if (Depth > MostBlockDepth)
		{
			return FValidation::Fail("too_deep", Path, "blocks are nested " + std::to_string(MostBlockDepth) + " deep at the most");
		}
		if (++Blocks > MostBlockNodes)
		{
			return FValidation::Fail("too_many_blocks", Path, "a page has " + std::to_string(MostBlockNodes) + " blocks at the most");
		}
		if (!Node.is_object() || !Node.contains("id") || !Node["id"].is_string() || !Node.contains("type") || !Node["type"].is_string() || !Node.contains("version") ||
		    !IsWholeNumber(Node["version"]))
		{
			return FValidation::Fail("invalid_block", Path, "a block needs a text id, a text type, an integer version and props");
		}
		const std::string Id = Node["id"].get<std::string>();
		if (Id.size() != 32 || !std::all_of(Id.begin(), Id.end(), [](char Letter)
		{ return (Letter >= '0' && Letter <= '9') || (Letter >= 'a' && Letter <= 'f'); }))
		{
			return FValidation::Fail("invalid_id", Path + ".id", "a block id is 32 lowercase hex characters");
		}
		if (!Ids.insert(Id).second)
		{
			return FValidation::Fail("duplicate_id", Path + ".id", "this block id is used twice in the tree");
		}
		const std::string Type = Node["type"].get<std::string>();
		if (Type != ExpectedType)
		{
			return FValidation::Fail("wrong_type", Path + ".type", "expected " + ExpectedType + ", found " + Type);
		}
		const int64_t Version = Node["version"].get<int64_t>();
		if (Version <= 0 || Version > 1000 || !FindBlockType(Types, Type, static_cast<int>(Version)))
		{
			return HasBlockName(Types, Type) ? FValidation::Fail("unsupported_version", Path + ".version", "this block version is not supported")
			                                 : FValidation::Fail("unknown_type", Path + ".type", "this block type is not registered");
		}
		OutDef = FindBlockType(Types, Type, static_cast<int>(Version));
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckBlock(const FJson& Node, const std::string& Path, size_t Depth, const std::string& ExpectedType)
	{
		const FBlockTypeDef* Definition = nullptr;
		const FValidation Identity = CheckBlockIdentity(Node, Path, Depth, ExpectedType, Definition);
		if (!Identity.bOk)
		{
			return Identity;
		}
		if (!ExactBlockKeys(Node, *Definition))
		{
			return FValidation::Fail("unknown_key", Path, "this block has a member its type does not allow");
		}
		if (!Node.contains("props") || !Node["props"].is_object())
		{
			return FValidation::Fail("invalid_props", Path + ".props", "a block needs a props object");
		}
		const FValidation Props = CheckProps(Node["props"], *Definition, Path);
		if (!Props.bOk)
		{
			return Props;
		}
		return CheckSlots(Node, *Definition, Path, Depth);
	}

	inline FValidation FTreeChecker::CheckProps(const FJson& Props, const FBlockTypeDef& Definition, const std::string& Path)
	{
		for (const auto& [Key, Value] : Props.items())
		{
			const auto Found = std::find_if(Definition.Props.begin(), Definition.Props.end(), [&](const FPropertyDef& One)
			{ return One.Name == Key; });
			if (Found == Definition.Props.end())
			{
				return FValidation::Fail("unknown_property", Path + ".props." + Key, "this property is not part of the block");
			}
		}
		for (const FPropertyDef& Prop : Definition.Props)
		{
			if (!Props.contains(Prop.Name))
			{
				return FValidation::Fail("missing_property", Path + ".props." + Prop.Name, "this property is required");
			}
			const FValidation Checked = CheckProperty(Prop, Props[Prop.Name], Path + ".props." + Prop.Name);
			if (!Checked.bOk)
			{
				return Checked;
			}
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckSlots(const FJson& Node, const FBlockTypeDef& Definition, const std::string& Path, size_t Depth)
	{
		if (Definition.Slots.empty())
		{
			return FValidation::Pass();
		}
		if (!Node.contains("slots") || !Node["slots"].is_object())
		{
			return FValidation::Fail("invalid_slots", Path + ".slots", "this block needs a slots object");
		}
		const FJson& Slots = Node["slots"];
		for (const auto& [Key, Value] : Slots.items())
		{
			if (std::none_of(Definition.Slots.begin(), Definition.Slots.end(), [&](const FSlotDef& One)
			{ return One.Name == Key; }))
			{
				return FValidation::Fail("unknown_slot", Path + ".slots." + Key, "this slot is not part of the block");
			}
		}
		for (const FSlotDef& Slot : Definition.Slots)
		{
			const std::string SlotPath = Path + ".slots." + Slot.Name;
			if (!Slots.contains(Slot.Name) || !Slots[Slot.Name].is_array())
			{
				return FValidation::Fail("invalid_slot", SlotPath, "this slot must be a list of blocks");
			}
			const FJson& Children = Slots[Slot.Name];
			if (Children.size() < Slot.Min || Children.size() > Slot.Max)
			{
				return FValidation::Fail("slot_size", SlotPath, "this slot holds " + std::to_string(Slot.Min) + " to " + std::to_string(Slot.Max) + " blocks");
			}
			for (size_t At = 0; At < Children.size(); ++At)
			{
				const FJson& Child = Children[At];
				const std::string ChildPath = SlotPath + "[" + std::to_string(At) + "]";
				if (!Child.is_object() || !Child.contains("type") || !Child["type"].is_string() ||
				    std::find(Slot.ChildTypes.begin(), Slot.ChildTypes.end(), Child["type"].get<std::string>()) == Slot.ChildTypes.end())
				{
					return FValidation::Fail("wrong_slot_child", ChildPath, "this block is not allowed in this slot");
				}
				const FValidation Checked = CheckBlock(Child, ChildPath, Depth + 1, Child["type"].get<std::string>());
				if (!Checked.bOk)
				{
					return Checked;
				}
			}
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckTextProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path)
	{
		if (!Value.is_string())
		{
			return FValidation::Fail("wrong_type", Path, "expected text");
		}
		return CheckTextValue(Value.get<std::string>(), Prop.MinText, Prop.MaxText, Prop.bNonBlank, Prop.bMultiLine, Path);
	}

	inline FValidation FTreeChecker::CheckIntegerProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path)
	{
		if (!IsWholeNumber(Value))
		{
			return FValidation::Fail("wrong_type", Path, "expected a whole number");
		}
		if (Value.get<int64_t>() < Prop.MinInt || Value.get<int64_t>() > Prop.MaxInt)
		{
			return FValidation::Fail("out_of_range", Path, "the number is outside " + std::to_string(Prop.MinInt) + " to " + std::to_string(Prop.MaxInt));
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckEnumProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path)
	{
		if (!Value.is_string())
		{
			return FValidation::Fail("wrong_type", Path, "expected one of the allowed tokens");
		}
		return std::find(Prop.Choices.begin(), Prop.Choices.end(), Value.get<std::string>()) != Prop.Choices.end()
		           ? FValidation::Pass()
		           : FValidation::Fail("unknown_token", Path, "this token is not allowed");
	}

	// review: fable: image blocks name an attachment id that must be approved for this site, with safe alt rules.
	inline FValidation FTreeChecker::CheckAssetProperty(const FJson& Value, const std::string& Path)
	{
		if (!Value.is_object())
		{
			return FValidation::Fail("wrong_type", Path, "expected an asset object");
		}
		std::string Extra, Missing;
		if (!ExactKeys(Value, {"attachment_id", "alt", "decorative"}, Extra, Missing))
		{
			return FValidation::Fail("unknown_property", Path, "an asset names attachment_id, alt and decorative only");
		}
		if (!IsWholeNumber(Value["attachment_id"]) || Value["attachment_id"].get<int64_t>() <= 0)
		{
			return FValidation::Fail("invalid_asset", Path + ".attachment_id", "attachment_id must be a positive whole number");
		}
		const st_id Attachment = Value["attachment_id"].get<st_id>();
		if (std::find(Assets.begin(), Assets.end(), Attachment) == Assets.end())
		{
			return FValidation::Fail("unknown_asset", Path + ".attachment_id", "this attachment is not an approved asset of the site");
		}
		if (!Value["alt"].is_string() || !Value["decorative"].is_boolean())
		{
			return FValidation::Fail("invalid_asset", Path, "an asset needs alt text and decorative as true or false");
		}
		const std::string Alt = Value["alt"].get<std::string>();
		const bool bDecorative = Value["decorative"].get<bool>();
		const FValidation AltCheck = CheckTextValue(Alt, 0, MostAltChars, false, false, Path + ".alt");
		if (!AltCheck.bOk)
		{
			return AltCheck;
		}
		if (bDecorative && !Alt.empty())
		{
			return FValidation::Fail("decorative_alt", Path + ".alt", "a decorative image has no alternative text");
		}
		return !bDecorative && IsBlank(Alt) ? FValidation::Fail("missing_alt", Path + ".alt", "an image that is not decorative needs alternative text") : FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckProperty(const FPropertyDef& Prop, const FJson& Value, const std::string& Path)
	{
		switch (Prop.Kind)
		{
			case EPropertyKind::Text:
				return CheckTextProperty(Prop, Value, Path);
			case EPropertyKind::Integer:
				return CheckIntegerProperty(Prop, Value, Path);
			case EPropertyKind::Boolean:
				return Value.is_boolean() ? FValidation::Pass() : FValidation::Fail("wrong_type", Path, "expected true or false");
			case EPropertyKind::Enum:
				return CheckEnumProperty(Prop, Value, Path);
			case EPropertyKind::Url:
				return Value.is_string() && IsSafeUrl(Value.get<std::string>()) ? FValidation::Pass()
				                                                                : FValidation::Fail("unsafe_url", Path, "only an absolute http or https URL is allowed");
			case EPropertyKind::Asset:
				return CheckAssetProperty(Value, Path);
			case EPropertyKind::RichText:
				return CheckRichDoc(Value, Path);
		}
		return FValidation::Fail("invalid_schema", Path, "unknown property kind");
	}

	inline FValidation FTreeChecker::CheckRichDoc(const FJson& Doc, const std::string& Path)
	{
		if (!Doc.is_object())
		{
			return FValidation::Fail("invalid_rich_text", Path, "rich text must be a JSON document object");
		}
		std::string Extra, Missing;
		if (!OnlyKeys(Doc, {"type", "content"}, Extra) || !Doc.contains("type") || !Doc["type"].is_string() || Doc["type"].get<std::string>() != "doc")
		{
			return FValidation::Fail("invalid_rich_text", Path, "the document root is {\"type\":\"doc\",\"content\":[...]}");
		}
		if (Doc.contains("content") && !Doc["content"].is_array())
		{
			return FValidation::Fail("invalid_rich_text", Path + ".content", "the document content must be a list");
		}
		const FValidation Counted = CountRich(Path);
		if (!Counted.bOk)
		{
			return Counted;
		}
		if (!Doc.contains("content"))
		{
			return FValidation::Pass();
		}
		for (size_t At = 0; At < Doc["content"].size(); ++At)
		{
			const FValidation Checked = CheckRichNode(Doc["content"][At], Path + ".content[" + std::to_string(At) + "]", 1);
			if (!Checked.bOk)
			{
				return Checked;
			}
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckParagraphOrHeading(const FJson& Node, const std::string& Path, size_t Depth, bool bHeading)
	{
		std::string Extra, Missing;
		if (!OnlyKeys(Node, bHeading ? std::initializer_list<std::string_view>{"type", "attrs", "content"} : std::initializer_list<std::string_view>{"type", "content"}, Extra))
		{
			return FValidation::Fail("unknown_key", Path, bHeading ? "a heading has type, attrs and optional content only" : "a paragraph has type and optional content only");
		}
		if (bHeading)
		{
			if (!Node.contains("attrs") || !Node["attrs"].is_object())
			{
				return FValidation::Fail("invalid_rich_text", Path, "a heading needs attrs.level 2 to 4");
			}
			std::string AttrExtra, AttrMissing;
			if (!ExactKeys(Node["attrs"], {"level"}, AttrExtra, AttrMissing) || !IsWholeNumber(Node["attrs"]["level"]))
			{
				return FValidation::Fail("unknown_attribute", Path + ".attrs", "a heading has level only");
			}
			const int64_t Level = Node["attrs"]["level"].get<int64_t>();
			if (Level < 2 || Level > 4)
			{
				return FValidation::Fail("out_of_range", Path + ".attrs.level", "a rich-text heading level is 2 to 4");
			}
		}
		return CheckInlineList(Node, Path, Depth);
	}

	inline FValidation FTreeChecker::CheckList(const FJson& Node, const std::string& Path, size_t Depth, bool bOrdered)
	{
		std::string Extra, Missing;
		if (!OnlyKeys(Node, bOrdered ? std::initializer_list<std::string_view>{"type", "attrs", "content"} : std::initializer_list<std::string_view>{"type", "content"}, Extra))
		{
			return FValidation::Fail("unknown_key", Path, "a list has type, optional attrs and content only");
		}
		if (bOrdered && Node.contains("attrs"))
		{
			std::string AttrExtra, AttrMissing;
			if (!Node["attrs"].is_object() || !ExactKeys(Node["attrs"], {"start"}, AttrExtra, AttrMissing) || !IsWholeNumber(Node["attrs"]["start"]))
			{
				return FValidation::Fail("unknown_attribute", Path + ".attrs", "an ordered list has attrs.start only");
			}
			const int64_t Start = Node["attrs"]["start"].get<int64_t>();
			if (Start < 1 || Start > 1000)
			{
				return FValidation::Fail("out_of_range", Path + ".attrs.start", "an ordered list starts from 1 to 1000");
			}
		}
		return CheckRichChildren(Node, Path, Depth, {"list_item"}, 1, 100);
	}

	inline FValidation FTreeChecker::CheckRichNode(const FJson& Node, const std::string& Path, size_t Depth)
	{
		if (Depth > MostRichTextDepth)
		{
			return FValidation::Fail("too_deep", Path, "rich text is nested too deeply");
		}
		if (!Node.is_object() || !Node.contains("type") || !Node["type"].is_string())
		{
			return FValidation::Fail("invalid_rich_text", Path, "every rich-text node needs a type");
		}
		const FValidation Counted = CountRich(Path);
		if (!Counted.bOk)
		{
			return Counted;
		}
		const std::string Type = Node["type"].get<std::string>();
		if (Type == "paragraph")
		{
			return CheckParagraphOrHeading(Node, Path, Depth, false);
		}
		if (Type == "heading")
		{
			return CheckParagraphOrHeading(Node, Path, Depth, true);
		}
		if (Type == "bullet_list" || Type == "ordered_list")
		{
			return CheckList(Node, Path, Depth, Type == "ordered_list");
		}
		if (Type == "list_item")
		{
			std::string Extra, Missing;
			if (!ExactKeys(Node, {"type", "content"}, Extra, Missing))
			{
				return FValidation::Fail("unknown_key", Path, "a list item has type and content only");
			}
			return CheckRichChildren(Node, Path, Depth, {"paragraph"}, 1, 10);
		}
		if (Type == "blockquote")
		{
			std::string Extra, Missing;
			if (!ExactKeys(Node, {"type", "content"}, Extra, Missing))
			{
				return FValidation::Fail("unknown_key", Path, "a blockquote has type and content only");
			}
			return CheckRichChildren(Node, Path, Depth, {"paragraph", "heading"}, 1, 50);
		}
		return FValidation::Fail("unknown_rich_node", Path + ".type", "this rich-text node is not allowed");
	}

	inline FValidation FTreeChecker::CheckRichChildren(const FJson& Node, const std::string& Path, size_t Depth, std::initializer_list<std::string_view> Allowed, size_t Min, size_t Max)
	{
		if (!Node.contains("content") || !Node["content"].is_array())
		{
			return FValidation::Fail("invalid_rich_text", Path + ".content", "this node needs a content list");
		}
		const FJson& Children = Node["content"];
		if (Children.size() < Min || Children.size() > Max)
		{
			return FValidation::Fail("child_count", Path + ".content", "this node holds " + std::to_string(Min) + " to " + std::to_string(Max) + " children");
		}
		for (size_t At = 0; At < Children.size(); ++At)
		{
			const FJson& Child = Children[At];
			if (!Child.is_object() || !Child.contains("type") || !Child["type"].is_string() ||
			    std::find(Allowed.begin(), Allowed.end(), std::string_view(Child["type"].get<std::string>())) == Allowed.end())
			{
				return FValidation::Fail("wrong_slot_child", Path + ".content[" + std::to_string(At) + "]", "this child is not allowed here");
			}
			const FValidation Checked = CheckRichNode(Child, Path + ".content[" + std::to_string(At) + "]", Depth + 1);
			if (!Checked.bOk)
			{
				return Checked;
			}
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckInlineList(const FJson& Node, const std::string& Path, size_t Depth)
	{
		if (!Node.contains("content"))
		{
			return FValidation::Pass();
		}
		if (!Node["content"].is_array() || Node["content"].size() > MostInlineChildren)
		{
			return FValidation::Fail("invalid_rich_text", Path + ".content", "inline content is a bounded list");
		}
		for (size_t At = 0; At < Node["content"].size(); ++At)
		{
			const FJson& Child = Node["content"][At];
			const FValidation Checked = CheckInline(Child, Path + ".content[" + std::to_string(At) + "]", Depth + 1);
			if (!Checked.bOk)
			{
				return Checked;
			}
		}
		return FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckLinkMark(const FJson& Mark, const std::string& Path)
	{
		std::string Extra, Missing;
		if (!ExactKeys(Mark, {"type", "attrs"}, Extra, Missing) || !Mark["attrs"].is_object())
		{
			return FValidation::Fail("invalid_link", Path, "a link mark has attrs.href only");
		}
		std::string AttrExtra, AttrMissing;
		if (!ExactKeys(Mark["attrs"], {"href"}, AttrExtra, AttrMissing) || !Mark["attrs"]["href"].is_string())
		{
			return FValidation::Fail("invalid_link", Path + ".attrs", "a link mark has attrs.href only");
		}
		return IsSafeUrl(Mark["attrs"]["href"].get<std::string>()) ? FValidation::Pass()
		                                                           : FValidation::Fail("unsafe_url", Path + ".attrs.href", "only an absolute http or https URL is allowed");
	}

	inline FValidation FTreeChecker::CheckMarks(const FJson& Marks, const std::string& Path)
	{
		if (!Marks.is_array() || Marks.size() > 3)
		{
			return FValidation::Fail("invalid_marks", Path, "marks are an array of at most three entries");
		}
		std::set<std::string> Seen;
		for (size_t At = 0; At < Marks.size(); ++At)
		{
			const FJson& Mark = Marks[At];
			const std::string MarkPath = Path + "[" + std::to_string(At) + "]";
			if (!Mark.is_object() || !Mark.contains("type") || !Mark["type"].is_string())
			{
				return FValidation::Fail("invalid_marks", MarkPath, "a mark needs a type");
			}
			const std::string Kind = Mark["type"].get<std::string>();
			if (Kind != "strong" && Kind != "em" && Kind != "link")
			{
				return FValidation::Fail("unknown_mark", MarkPath + ".type", "only strong, em and link marks are allowed");
			}
			if (!Seen.insert(Kind).second)
			{
				return FValidation::Fail("duplicate_mark", MarkPath, "a mark type may appear once");
			}
			if (Kind == "link")
			{
				const FValidation Checked = CheckLinkMark(Mark, MarkPath);
				if (!Checked.bOk)
				{
					return Checked;
				}
			}
			else
			{
				std::string Extra, Missing;
				if (!ExactKeys(Mark, {"type"}, Extra, Missing))
				{
					return FValidation::Fail("unknown_attribute", MarkPath, "this mark takes no attributes");
				}
			}
		}
		return FValidation::Pass();
	}

	// review: fable: text nodes are plain data with closed marks; only safe link hrefs and fixed marks survive.
	inline FValidation FTreeChecker::CheckTextNode(const FJson& Node, const std::string& Path)
	{
		std::string Extra, Missing;
		if (!OnlyKeys(Node, {"type", "text", "marks"}, Extra))
		{
			return FValidation::Fail("unknown_key", Path, "a text node has type, text and optional marks only");
		}
		if (!Node.contains("text") || !Node["text"].is_string())
		{
			return FValidation::Fail("invalid_rich_text", Path + ".text", "a text node needs text");
		}
		const std::string Text = Node["text"].get<std::string>();
		if (Text.empty() || Text.size() > MostTextBytes || !IsCleanText(Text, true))
		{
			return FValidation::Fail("text_value", Path + ".text", "a text node is 1 to " + std::to_string(MostTextBytes) + " bytes of clean UTF-8");
		}
		return Node.contains("marks") ? CheckMarks(Node["marks"], Path + ".marks") : FValidation::Pass();
	}

	inline FValidation FTreeChecker::CheckInline(const FJson& Node, const std::string& Path, size_t Depth)
	{
		if (Depth > MostRichTextDepth)
		{
			return FValidation::Fail("too_deep", Path, "rich text is nested too deeply");
		}
		if (!Node.is_object() || !Node.contains("type") || !Node["type"].is_string())
		{
			return FValidation::Fail("invalid_rich_text", Path, "an inline node needs a type");
		}
		const FValidation Counted = CountRich(Path);
		if (!Counted.bOk)
		{
			return Counted;
		}
		const std::string Type = Node["type"].get<std::string>();
		if (Type == "hard_break")
		{
			std::string Extra, Missing;
			return ExactKeys(Node, {"type"}, Extra, Missing) ? FValidation::Pass() : FValidation::Fail("unknown_key", Path, "a hard break has type only");
		}
		return Type == "text" ? CheckTextNode(Node, Path) : FValidation::Fail("unknown_rich_node", Path + ".type", "this inline node is not allowed");
	}

} // namespace Studio
