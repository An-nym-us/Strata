// The generic Studio lifecycle over its models: change sets, drafts, previews, publication and rollback.
// Apps that depend on Studio call these functions; only the Settings role may change Studio content.
#pragma once

#include "Studio.h"
#include "StudioBlocks.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Studio
{

	using namespace Strata;

	inline FRecordset CreateChangeSetWithDraft(const FEnv& Env, const FEnv& SudoEnv, const FRecordset&, std::string_view Name, std::string_view Summary, st_id CompanyId,
	                                           std::string_view EntityKind, std::string_view EntityKey, std::string_view Content, st_id BaseRevision, int64_t Generation);
	inline FRecordset PublishChecked(const FEnv& Env, const FEnv& SudoEnv, FRecordset& ChangeSet, const FRecordset& Draft, const FRecordset& Entity, std::string_view Content,
	                                 std::string_view Digest);
	inline FRecordset RollbackTarget(const FEnv& Env, const FEnv& SudoEnv, const FRecordset& Target, const FRecordset& Entity, int64_t Generation);

	inline bool IsStudioUser(const FEnv& Env)
	{
		return Env.IsSudo() || Env.HasGroup("base.group_system");
	}

	inline void RequireStudioUser(const FEnv& Env)
	{
		if (!IsStudioUser(Env))
		{
			throw FAccessError("Studio is for the Settings role");
		}
	}

	// review: fable: the companies a Studio user works in, for writers and preview alike.
	inline std::vector<st_id> AllowedCompanies(const FEnv& Env)
	{
		const FRecordset User = Env.User();
		if (User.IsEmpty())
		{
			return {};
		}
		if (User.Get("all_companies").AsBool())
		{
			return Base::Search(Env.Sudo()["res.company"], FDomain()).Ids();
		}
		return User.Related("company_ids").Ids(); // none listed is none: what a request says of its company adds nothing
	}

	inline bool MayUseCompany(const FEnv& Env, st_id CompanyId)
	{
		if (Env.IsSudo())
		{
			return CompanyId != 0;
		}
		const std::vector<st_id> Allowed = AllowedCompanies(Env);
		return std::find(Allowed.begin(), Allowed.end(), CompanyId) != Allowed.end();
	}

	inline void RequireMayUseCompany(const FEnv& Env, st_id CompanyId)
	{
		if (!MayUseCompany(Env, CompanyId))
		{
			throw FAccessError("that company is not one you work in");
		}
	}

	inline FRecordset LoadOne(const FEnv& SudoEnv, const char* Model, st_id Id)
	{
		return Id > 0 ? Base::Search(SudoEnv[Model], FDomain{{"id", ST_EQ, Id}}.Limit(1)) : FRecordset();
	}

	// review: fable: the singleton setting row lock serializes Studio mutations; publication also advances generation.
	inline FRecordset LockSetting(const FEnv& Env, bool bAdvanceGeneration, int64_t& NewGeneration)
	{
		FEnv SudoEnv = Env.Sudo();
		FRecordset Setting = Base::Search(SudoEnv["studio.setting"], FDomain().OrderBy("id").Limit(1));
		if (Setting.IsEmpty())
		{
			Setting = Base::Create(SudoEnv["studio.setting"], SudoEnv.Vals({}));
		}
		if (bAdvanceGeneration)
		{
			NewGeneration = Setting.Increment("generation", 1) + 1;
		}
		else
		{
			Setting.Increment("lock_version", 1);
			NewGeneration = Setting.Get("generation").AsInt();
		}
		Base::Write(Setting, SudoEnv.Vals({{"updated_at", Now()}}));
		return Setting;
	}

	inline void AddEvent(const FEnv& SudoEnv, const FRecordset& ChangeSet, st_id ActorId, const std::string& Kind, const FJson& Detail)
	{
		const std::string DetailText = DumpJson(Detail);
		Base::Create(SudoEnv["studio.event"], SudoEnv.Vals({{"change_set_id", FValue::Ref(ChangeSet.Id())},
		                                                    {"entity_kind", ChangeSet.Get("entity_kind")},
		                                                    {"entity_key", ChangeSet.Get("entity_key")},
		                                                    {"company_id", FValue::Ref(ChangeSet.Get("company_id").AsInt())},
		                                                    {"actor_id", FValue::Ref(ActorId)},
		                                                    {"kind", Kind},
		                                                    {"detail", DetailText},
		                                                    {"at", Now()}}));
	}

	inline FRecordset FindEntity(const FEnv& SudoEnv, std::string_view Kind, std::string_view Key)
	{
		return Base::Search(SudoEnv["studio.entity"], FDomain{{"entity_kind", ST_EQ, Kind}, {"entity_key", ST_EQ, Key}}.Limit(1));
	}

	// At most one open change set per entity keeps two editors from publishing the same target silently.
	inline bool HasOpenChangeSet(const FEnv& SudoEnv, std::string_view Kind, std::string_view Key)
	{
		const FRecordset Sets = Base::Search(SudoEnv["studio.change_set"], FDomain{{"entity_kind", ST_EQ, Kind}, {"entity_key", ST_EQ, Key}});
		for (uint32_t At = 0; At < Sets.Num(); ++At)
		{
			const std::string State(Sets[At].Get("state").AsStr());
			if (State == "draft" || State == "previewed")
			{
				return true;
			}
		}
		return false;
	}

	inline FRecordset CreateDraftRow(const FEnv& SudoEnv, st_id ChangeSetId, int64_t Number, std::string_view Content, std::string_view Digest, st_id AuthorId)
	{
		return Base::Create(SudoEnv["studio.draft_revision"], SudoEnv.Vals({{"change_set_id", FValue::Ref(ChangeSetId)},
		                                                                    {"number", Number},
		                                                                    {"content", Content},
		                                                                    {"digest", Digest},
		                                                                    {"validation", "{}"},
		                                                                    {"created_by", FValue::Ref(AuthorId)},
		                                                                    {"created_at", Now()}}));
	}

	inline FRecordset CreatePublishedRow(const FEnv& SudoEnv, const FRecordset& ChangeSet, std::string_view Kind, std::string_view Key, st_id CompanyId, int64_t Number,
	                                     st_id ParentId, st_id DraftId, std::string_view Content, std::string_view Digest, st_id PublisherId, int64_t Generation)
	{
		return Base::Create(SudoEnv["studio.published_revision"], SudoEnv.Vals({{"entity_kind", Kind},
		                                                                        {"entity_key", Key},
		                                                                        {"company_id", FValue::Ref(CompanyId)},
		                                                                        {"number", Number},
		                                                                        {"parent_revision_id", ParentId},
		                                                                        {"origin_draft_revision_id", DraftId},
		                                                                        {"change_set_id", FValue::Ref(ChangeSet.Id())},
		                                                                        {"schema_version", 1},
		                                                                        {"content", Content},
		                                                                        {"digest", Digest},
		                                                                        {"published_by", FValue::Ref(PublisherId)},
		                                                                        {"published_at", Now()},
		                                                                        {"generation", Generation}}));
	}

	inline FRecordset CreateChangeSetRow(const FEnv& SudoEnv, std::string_view Name, std::string_view Summary, st_id CompanyId, std::string_view Kind, std::string_view Key,
	                                     st_id AuthorId, int64_t BaseGeneration, st_id BaseRevision)
	{
		return Base::Create(SudoEnv["studio.change_set"], SudoEnv.Vals({{"name", Name},
		                                                                {"summary", Summary},
		                                                                {"author_id", FValue::Ref(AuthorId)},
		                                                                {"company_id", FValue::Ref(CompanyId)},
		                                                                {"state", "draft"},
		                                                                {"base_generation", BaseGeneration},
		                                                                {"entity_kind", Kind},
		                                                                {"entity_key", Key},
		                                                                {"base_published_revision_id", BaseRevision},
		                                                                {"created_at", Now()}}));
	}

	inline FRecordset LoadChangeSet(const FEnv& Env, const FEnv& SudoEnv, st_id Id, bool bCheckCompany = true)
	{
		FRecordset ChangeSet = LoadOne(SudoEnv, "studio.change_set", Id);
		if (ChangeSet.IsEmpty())
		{
			throw FMissingError("there is no such change set");
		}
		if (bCheckCompany && !MayUseCompany(Env, ChangeSet.Get("company_id").AsInt()))
		{
			throw FMissingError("there is no such change set");
		}
		return ChangeSet;
	}

	inline FRecordset RefreshChangeSet(const FEnv& SudoEnv, st_id Id)
	{
		return LoadOne(SudoEnv, "studio.change_set", Id);
	}

	// review: fable: target company, one open change set per entity, base publication pointer captured after lock.
	inline FRecordset CreateChangeSet(const FEnv& Env, std::string_view Name, std::string_view Summary, st_id CompanyId, std::string_view EntityKind, std::string_view EntityKey,
	                                  std::string_view Content, st_id BasePublishedRevisionId)
	{
		RequireStudioUser(Env);
		RequireMayUseCompany(Env, CompanyId);
		const auto IsKey = [](std::string_view Text)
		{ return !Text.empty() && Text.size() <= MostPageKeyChars && std::all_of(Text.begin(), Text.end(), [](char Letter)
		  { return IsAsciiLowerDigit(Letter) || Letter == '.' || Letter == '_' || Letter == '-'; }); };
		if (Name.empty() || Name.size() > MostTitleChars || !IsCleanText(Name) || Summary.size() > MostTextBytes || !IsCleanText(Summary, true) || !IsKey(EntityKind) || !IsKey(EntityKey) ||
		    Content.empty() || Content.size() > MostContentBytes)
		{
			throw FValidationError("a change set needs a clean name, a short summary, a target and bounded content");
		}
		int64_t Generation = 0;
		FRecordset Setting = LockSetting(Env, false, Generation);
		const FEnv SudoEnv = Env.Sudo();
		FRecordset Entity = FindEntity(SudoEnv, EntityKind, EntityKey);
		if (Entity.IsEmpty())
		{
			Entity = Base::Create(SudoEnv["studio.entity"], SudoEnv.Vals({{"entity_kind", EntityKind}, {"entity_key", EntityKey}, {"company_id", FValue::Ref(CompanyId)}, {"active", true}}));
		}
		else
		{
			if (Entity.Get("company_id").AsInt() != CompanyId)
			{
				throw FMissingError("there is no such target"); // as one that is not there: another company's is not told of
			}
			if (Entity.Get("current_published_revision_id").AsInt() != BasePublishedRevisionId)
			{
				throw FError("conflict: the target changed since this draft began");
			}
		}
		if (HasOpenChangeSet(SudoEnv, EntityKind, EntityKey))
		{
			throw FError("conflict: this target already has an open change set");
		}
		return CreateChangeSetWithDraft(Env, SudoEnv, Setting, Name, Summary, CompanyId, EntityKind, EntityKey, Content, BasePublishedRevisionId, Generation);
	}

	inline FRecordset CreateChangeSetWithDraft(const FEnv& Env, const FEnv& SudoEnv, const FRecordset&, std::string_view Name, std::string_view Summary, st_id CompanyId,
	                                           std::string_view EntityKind, std::string_view EntityKey, std::string_view Content, st_id BaseRevision, int64_t Generation)
	{
		FRecordset ChangeSet = CreateChangeSetRow(SudoEnv, Name, Summary, CompanyId, EntityKind, EntityKey, Env.Uid(), Generation, BaseRevision);
		const std::string Digest = Sha256Hex(Content);
		FRecordset Draft = CreateDraftRow(SudoEnv, ChangeSet.Id(), 1, Content, Digest, Env.Uid());
		Base::Write(ChangeSet, SudoEnv.Vals({{"current_draft_revision_id", Draft.Id()}}));
		FJson Detail = FJson::object();
		Detail["draft_revision_id"] = Draft.Id();
		Detail["digest"] = Digest;
		Detail["number"] = 1;
		AddEvent(SudoEnv, ChangeSet, Env.Uid(), "saved", Detail);
		return RefreshChangeSet(SudoEnv, ChangeSet.Id());
	}

	// review: fable: optimistic digest check after the setting lock so concurrent saves leave one winner.
	inline FRecordset AppendDraft(const FEnv& Env, st_id ChangeSetId, std::string_view ExpectedDigest, std::string_view Content)
	{
		RequireStudioUser(Env);
		if (Content.empty() || Content.size() > MostContentBytes)
		{
			throw FValidationError("the page content is empty or too large");
		}
		int64_t Generation = 0;
		LockSetting(Env, false, Generation);
		const FEnv SudoEnv = Env.Sudo();
		FRecordset ChangeSet = LoadChangeSet(Env, SudoEnv, ChangeSetId);
		const std::string State(ChangeSet.Get("state").AsStr());
		if (State != "draft" && State != "previewed")
		{
			throw FError("conflict: this change set is closed");
		}
		const FRecordset Prev = LoadOne(SudoEnv, "studio.draft_revision", ChangeSet.Get("current_draft_revision_id").AsInt());
		if (Prev.IsEmpty() || std::string_view(Prev.Get("digest").AsStr()) != ExpectedDigest)
		{
			throw FError("conflict: the draft changed since it was read; reload before saving");
		}
		const std::string Digest = Sha256Hex(Content);
		const int64_t Number = Prev.Get("number").AsInt() + 1;
		const FRecordset Draft = CreateDraftRow(SudoEnv, ChangeSet.Id(), Number, Content, Digest, Env.Uid());
		Base::Write(ChangeSet, SudoEnv.Vals({{"current_draft_revision_id", Draft.Id()}, {"preview_revision_id", 0}, {"state", "draft"}}));
		FJson Detail = FJson::object();
		Detail["draft_revision_id"] = Draft.Id();
		Detail["digest"] = Digest;
		Detail["number"] = Number;
		AddEvent(SudoEnv, ChangeSet, Env.Uid(), "saved", Detail);
		return RefreshChangeSet(SudoEnv, ChangeSet.Id());
	}

	inline FRecordset PreviewChangeSet(const FEnv& Env, st_id ChangeSetId)
	{
		RequireStudioUser(Env);
		int64_t Generation = 0;
		LockSetting(Env, false, Generation);
		const FEnv SudoEnv = Env.Sudo();
		FRecordset ChangeSet = LoadChangeSet(Env, SudoEnv, ChangeSetId);
		const std::string State(ChangeSet.Get("state").AsStr());
		if (State != "draft" && State != "previewed")
		{
			throw FError("conflict: this change set is closed");
		}
		const FRecordset Draft = LoadOne(SudoEnv, "studio.draft_revision", ChangeSet.Get("current_draft_revision_id").AsInt());
		if (Draft.IsEmpty())
		{
			throw FMissingError("the change set has no draft revision");
		}
		const std::string_view Content = Draft.Get("content").AsStr();
		const std::string_view Digest = Draft.Get("digest").AsStr();
		if (Sha256Hex(Content) != Digest)
		{
			throw FError("the draft revision does not match its digest");
		}
		const FRecordset Preview = Base::Create(SudoEnv["studio.preview"], SudoEnv.Vals({{"change_set_id", FValue::Ref(ChangeSet.Id())},
		                                                                                 {"draft_revision_id", FValue::Ref(Draft.Id())},
		                                                                                 {"digest", Digest},
		                                                                                 {"created_by", FValue::Ref(Env.Uid())},
		                                                                                 {"created_at", Now()},
		                                                                                 {"expires_at", Now().AddSeconds(static_cast<double>(PreviewLifetimeMicros) / 1000000.0)},
		                                                                                 {"compiled_content", Content},
		                                                                                 {"status", "ready"}}));
		Base::Write(ChangeSet, SudoEnv.Vals({{"preview_revision_id", Draft.Id()}, {"state", "previewed"}}));
		FJson Detail = FJson::object();
		Detail["preview_id"] = Preview.Id();
		Detail["draft_revision_id"] = Draft.Id();
		Detail["digest"] = std::string(Digest);
		AddEvent(SudoEnv, ChangeSet, Env.Uid(), "previewed", Detail);
		return RefreshChangeSet(SudoEnv, ChangeSet.Id());
	}

	inline FRecordset FindReadyPreview(const FEnv& SudoEnv, st_id ChangeSetId, st_id DraftRevisionId, std::string_view Digest)
	{
		const FRecordset Previews = Base::Search(SudoEnv["studio.preview"], FDomain{{"change_set_id", ST_EQ, FValue::Ref(ChangeSetId)},
		                                                                            {"draft_revision_id", ST_EQ, FValue::Ref(DraftRevisionId)},
		                                                                            {"status", ST_EQ, "ready"}}
		                                                                        .OrderBy("id desc"));
		for (uint32_t At = 0; At < Previews.Num(); ++At)
		{
			// review: fable: a preview older than its lifetime counts for nothing: neither shown nor published from.
			if (std::string_view(Previews[At].Get("digest").AsStr()) == Digest && Previews[At].Get("expires_at").AsDatetime().Micros > FDatetimeValue::Now().Micros)
			{
				return Previews[At];
			}
		}
		return FRecordset();
	}

	// review: fable: publish requires the exact current draft preview and base pointer inside a serialized transaction.
	inline FRecordset PublishChangeSet(const FEnv& Env, st_id ChangeSetId, std::string_view ExpectedDigest)
	{
		RequireStudioUser(Env);
		int64_t Generation = 0;
		LockSetting(Env, false, Generation);
		const FEnv SudoEnv = Env.Sudo();
		FRecordset ChangeSet = LoadChangeSet(Env, SudoEnv, ChangeSetId);
		if (std::string(ChangeSet.Get("state").AsStr()) != "previewed")
		{
			throw FError("conflict: preview the current draft before publishing");
		}
		const FRecordset Draft = LoadOne(SudoEnv, "studio.draft_revision", ChangeSet.Get("current_draft_revision_id").AsInt());
		if (Draft.IsEmpty())
		{
			throw FMissingError("the change set has no draft revision");
		}
		const std::string_view Content = Draft.Get("content").AsStr();
		const std::string_view Digest = Draft.Get("digest").AsStr();
		if (ExpectedDigest.empty() || Digest != ExpectedDigest) // what is published is what its publisher saw, always said
		{
			throw FError("conflict: the draft changed since it was previewed");
		}
		const FRecordset Preview = FindReadyPreview(SudoEnv, ChangeSet.Id(), Draft.Id(), Digest);
		if (Preview.IsEmpty() || std::string_view(Preview.Get("compiled_content").AsStr()) != Content || Sha256Hex(Content) != Digest)
		{
			throw FError("conflict: preview the current draft before publishing");
		}
		const FRecordset Entity = FindEntity(SudoEnv, ChangeSet.Get("entity_kind").AsStr(), ChangeSet.Get("entity_key").AsStr());
		if (Entity.IsEmpty() || Entity.Get("current_published_revision_id").AsInt() != ChangeSet.Get("base_published_revision_id").AsInt())
		{
			throw FError("conflict: the target changed since this draft began");
		}
		return PublishChecked(Env, SudoEnv, ChangeSet, Draft, Entity, Content, Digest);
	}

	// Moves "shown now" from `Previous` (empty for a first publication) to `Published`, which the public may then read.
	inline void MakeCurrent(const FEnv& SudoEnv, const FRecordset& Previous, const FRecordset& Published)
	{
		if (!Previous.IsEmpty())
		{
			Base::Write(Previous, SudoEnv.Vals({{"is_current", false}}));
		}
		Base::Write(Published, SudoEnv.Vals({{"is_current", true}}));
	}

	// review: fable: immutable published revision, entity pointer and generation advance atomically; caller updates its row in the same transaction.
	inline FRecordset PublishChecked(const FEnv& Env, const FEnv& SudoEnv, FRecordset& ChangeSet, const FRecordset& Draft, const FRecordset& Entity, std::string_view Content,
	                                 std::string_view Digest)
	{
		int64_t NewGeneration = 0;
		LockSetting(Env, true, NewGeneration);
		const FRecordset Previous = LoadOne(SudoEnv, "studio.published_revision", Entity.Get("current_published_revision_id").AsInt());
		const int64_t Number = Previous.IsEmpty() ? 1 : Previous.Get("number").AsInt() + 1;
		FRecordset Published = CreatePublishedRow(SudoEnv, ChangeSet, ChangeSet.Get("entity_kind").AsStr(), ChangeSet.Get("entity_key").AsStr(), ChangeSet.Get("company_id").AsInt(), Number,
		                                          Previous.IsEmpty() ? 0 : Previous.Id(), Draft.Id(), Content, Digest, Env.Uid(), NewGeneration);
		Base::Write(Entity, SudoEnv.Vals({{"current_published_revision_id", Published.Id()}, {"schema_version", 1}, {"active", true}}));
		MakeCurrent(SudoEnv, Previous, Published);
		Base::Write(ChangeSet, SudoEnv.Vals({{"state", "published"}, {"published_revision_id", Published.Id()}, {"closed_at", Now()}}));
		FJson Detail = FJson::object();
		Detail["revision_id"] = Published.Id();
		Detail["number"] = Number;
		Detail["generation"] = NewGeneration;
		AddEvent(SudoEnv, ChangeSet, Env.Uid(), "published", Detail);
		return Published;
	}

	// review: fable: rollback appends a new revision, refuses current/open draft, and verifies company ownership.
	inline FRecordset RollbackPublishedRevision(const FEnv& Env, st_id RevisionId)
	{
		RequireStudioUser(Env);
		int64_t Generation = 0;
		LockSetting(Env, false, Generation);
		const FEnv SudoEnv = Env.Sudo();
		const FRecordset Target = LoadOne(SudoEnv, "studio.published_revision", RevisionId);
		if (Target.IsEmpty() || !MayUseCompany(Env, Target.Get("company_id").AsInt()))
		{
			throw FMissingError("there is no such published revision");
		}
		const FRecordset Entity = FindEntity(SudoEnv, Target.Get("entity_kind").AsStr(), Target.Get("entity_key").AsStr());
		if (Entity.IsEmpty() || Entity.Get("company_id").AsInt() != Target.Get("company_id").AsInt())
		{
			throw FError("conflict: this revision does not belong to its target");
		}
		if (HasOpenChangeSet(SudoEnv, Target.Get("entity_kind").AsStr(), Target.Get("entity_key").AsStr()))
		{
			throw FError("conflict: finish or abandon the open draft before rolling back");
		}
		return RollbackTarget(Env, SudoEnv, Target, Entity, Generation);
	}

	inline FRecordset RollbackTarget(const FEnv& Env, const FEnv& SudoEnv, const FRecordset& Target, const FRecordset& Entity, int64_t)
	{
		const st_id CurrentId = Entity.Get("current_published_revision_id").AsInt();
		if (CurrentId == Target.Id())
		{
			throw FError("conflict: that revision is already current");
		}
		const FRecordset Current = LoadOne(SudoEnv, "studio.published_revision", CurrentId);
		if (Current.IsEmpty())
		{
			throw FError("conflict: the target has no current published revision");
		}
		const std::string_view Content = Target.Get("content").AsStr();
		const std::string_view Digest = Target.Get("digest").AsStr();
		if (Sha256Hex(Content) != Digest)
		{
			throw FError("the revision to restore does not match its digest");
		}
		int64_t NewGeneration = 0;
		LockSetting(Env, true, NewGeneration);
		FRecordset ChangeSet = CreateChangeSetRow(SudoEnv, "Restore revision " + std::to_string(Target.Get("number").AsInt()), "Rollback through a new revision", Target.Get("company_id").AsInt(),
		                                          Target.Get("entity_kind").AsStr(), Target.Get("entity_key").AsStr(), Env.Uid(), 0, CurrentId);
		const FRecordset Draft = CreateDraftRow(SudoEnv, ChangeSet.Id(), 1, Content, Digest, Env.Uid());
		const FRecordset Published = CreatePublishedRow(SudoEnv, ChangeSet, Target.Get("entity_kind").AsStr(), Target.Get("entity_key").AsStr(), Target.Get("company_id").AsInt(),
		                                                Current.Get("number").AsInt() + 1, Current.Id(), Draft.Id(), Content, Digest, Env.Uid(), NewGeneration);
		Base::Write(ChangeSet, SudoEnv.Vals({{"current_draft_revision_id", Draft.Id()}, {"published_revision_id", Published.Id()}, {"state", "published"}, {"closed_at", Now()}}));
		Base::Write(Entity, SudoEnv.Vals({{"current_published_revision_id", Published.Id()}}));
		MakeCurrent(SudoEnv, Current, Published);
		FJson Detail = FJson::object();
		Detail["restores_revision_id"] = Target.Id();
		Detail["revision_id"] = Published.Id();
		Detail["number"] = Current.Get("number").AsInt() + 1;
		Detail["generation"] = NewGeneration;
		AddEvent(SudoEnv, ChangeSet, Env.Uid(), "rolled_back", Detail);
		return Published;
	}

	inline void EnsureSetting(const FEnv& Env)
	{
		const FEnv SudoEnv = Env.Sudo();
		if (Base::Search(SudoEnv["studio.setting"], FDomain().Limit(1)).IsEmpty())
		{
			Base::Create(SudoEnv["studio.setting"], SudoEnv.Vals({}));
		}
	}

} // namespace Studio
