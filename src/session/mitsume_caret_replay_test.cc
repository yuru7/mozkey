// Copyright 2026 Mozkey contributors
// SPDX-License-Identifier: BSD-3-Clause

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

#include "base/util.h"
#include "composer/composer.h"
#include "composer/table.h"
#include "config/character_form_manager.h"
#include "config/config_handler.h"
#include "data_manager/data_manager.h"
#include "engine/engine.h"
#include "mitsume/worker.h"
#include "protocol/commands.pb.h"
#include "protocol/config.pb.h"
#include "session/ime_context.h"
#include "session/keymap.h"
#include "session/session.h"
#include "testing/gunit.h"
#include "testing/mozctest.h"

namespace mozc::session {
namespace {
using Key = commands::KeyEvent;
using Context = commands::Context;
constexpr char kReading[] = "にじゅうだいなさいばーせきゅりてぃ";

constexpr char kTarget[] = "に重大なサイバーセキュリティ";

// Only score actual offers. Never append the expected answer to the menu.
class Probe : public mitsume::Worker {
 public:
  Ticket Submit(mitsume::Query q) override {
    last = std::move(q);
    return active = ++submitted;
  }
  bool Settled(Ticket t) override { return t == active; }
  void Expedite(Ticket, Deadline) override {}
  void Reset() override { active = 0; }
  void Discard(Ticket t) override {
    if (t == active) active = 0;
  }
  std::shared_ptr<const mitsume::Evidence> Take(Ticket t, Deadline) override {
    if (!t || t != active) return nullptr;
    active = 0;
    taken = t;
    auto e = std::make_shared<mitsume::Evidence>();
    e->reading = last.reading;
    e->surfaces = last.surfaces;
    for (const auto& s : e->surfaces) {
      e->scores.push_back(s == kTarget ? 0 : -5);
    }
    return e;
  }
  Ticket submitted = 0, active = 0, taken = 0;
  mitsume::Query last;
};

class CaretReplay : public testing::TestWithTempUserProfile {
 protected:
  enum Path { Edit, Direct, Paste };
  // StaleFirst and PrivateFlip inject host anomalies as negative controls.
  enum Read {
    Committed, WithPreedit, Contextless, StaleFirst, LostText, PrivateFlip, Pauses
  };
  void Replay(Path path, Read read) {
    auto data = DataManager::CreateFromFile(
        testing::GetSourcePath({"data_manager", "oss", "mozc.data"}),
        "\xEFMOZC\x0D\x0A");
    ASSERT_TRUE(data.ok()) << data.status();
    auto engine = Engine::CreateEngine(std::move(*data));
    ASSERT_TRUE(engine.ok()) << engine.status();
    auto probe = std::make_shared<Probe>();
    config::Config cfg;
    config::ConfigHandler::GetDefaultConfig(&cfg);
    cfg.set_use_mitsume_unified_ranking(true);
    cfg.set_use_live_conversion(true);
    cfg.set_live_conversion_delay_msec(200);
    cfg.set_live_conversion_min_key_length(2);
    cfg.set_use_auto_conversion(false);
    cfg.set_use_zenz_live_correction(false);
    cfg.set_preedit_method(config::Config::ROMAN);
    cfg.clear_overlay_keymaps();
    cfg.set_session_keymap(config::Config::MSIME);
    Session session(**engine, probe);
#ifdef _WIN32
    commands::Command on;
    session.IMEOn(&on);
#endif
    const auto& request = commands::Request::default_instance();
    session.SetRequest(request);
    auto table = std::make_shared<composer::Table>();
    table->InitializeWithRequestAndConfig(request, cfg);
    session.SetTable(table);
    session.SetConfig(cfg);
    session.SetKeyMapManager(std::make_shared<keymap::KeyMapManager>(cfg));
    config::CharacterFormManager::GetCharacterFormManager()->AddPreeditRule(
        "()", config::Config::HALF_WIDTH);
    config::CharacterFormManager::GetCharacterFormManager()->AddConversionRule(
        "()", config::Config::HALF_WIDTH);

    // Host tracks ASCII commits separately from the IME's visible composition.
    std::string doc, shown;
    size_t pos = 0;
    commands::Command cmd;
    auto mode = commands::HIRAGANA;
    auto display = [&] {
      if (cmd.output().status().has_mode()) mode = cmd.output().status().mode();
      shown.clear();
      for (const auto& s : cmd.output().preedit().segment()) shown += s.value();
    };
    auto fire = [&] {
      ASSERT_TRUE(cmd.output().has_callback());
      auto callback = cmd.output().callback().session_command();
      ASSERT_EQ(callback.type(), commands::SessionCommand::APPLY_LIVE_CONVERSION);
      cmd.Clear();
      auto* in = cmd.mutable_input();
      in->set_type(commands::Input::SEND_COMMAND);
      *in->mutable_command() = callback;
      in->mutable_context()->set_revision(17);
      ASSERT_TRUE(session.SendCommand(&cmd));
      display();
    };
    int strokes = 0;
    auto send = [&](char c, Key::SpecialKey special = Key::NO_SPECIALKEY) {
      cmd.Clear();
      auto* in = cmd.mutable_input();
      in->set_type(commands::Input::TEST_SEND_KEY);
      auto* ctx = in->mutable_context();
      ctx->set_revision(17);
      const bool lost = strokes == 2;
      if (read == Contextless ||
          (lost && (read == LostText || read == PrivateFlip))) {
        if (read == PrivateFlip) ctx->set_is_private_input(true);
        ctx->set_mitsume_context_policy(Context::MITSUME_BLOCKED);
        ctx->set_mitsume_contextless(true);
      } else {
        std::string left = doc.substr(0, pos);
        if (read == WithPreedit || read == Pauses) left += shown;
        if (read == StaleFirst && strokes == 1)
          left = "(SEC";
        const auto len = Util::CharsLen(left);
        ctx->set_preceding_text(std::string(
            Util::Utf8SubString(left, len > 20 ? len - 20 : 0)));
        ctx->set_following_text(doc.substr(pos));
        ctx->set_mitsume_context_policy(
            !shown.empty() && left.empty() ? Context::MITSUME_CONTINUATION_ONLY
                                           : Context::MITSUME_ALLOWED);
      }
      // Windows sends translated uppercase ASCII without a SHIFT modifier.
      if (c) {
        in->mutable_key()->set_key_code(c);
      } else {
        in->mutable_key()->set_special_key(special);
      }
      in->mutable_key()->set_activated(true);
      in->mutable_key()->set_mode(mode);
      auto check = cmd;
      check.mutable_input()->clear_context();
      check.mutable_input()->mutable_context()->set_revision(17);
      ASSERT_TRUE(session.TestSendKey(&check));
      if (check.output().consumed()) {
        in->set_type(commands::Input::SEND_KEY);
        ASSERT_TRUE(session.SendKey(&cmd));
      }
      if (!cmd.output().consumed()) {
        if (special == Key::LEFT && pos) --pos;
        else if (special == Key::RIGHT && pos < doc.size()) ++pos;
        else if (c) doc.insert(pos++, 1, c);
        else FAIL() << special;
      } else {
        const auto& result = cmd.output().result().value();
        doc.insert(pos, result);
        pos += result.size();
        display();
      }
      std::cerr << "key=" << (c ? std::string(1, c) : std::to_string(special))
                << " doc=" << doc << " pos=" << pos << " shown=" << shown
                << " ticket=" << probe->active << "\n";
    };
    auto commit = [&] {
      if (!shown.empty()) send(0, Key::ENTER);
      EXPECT_TRUE(shown.empty());
    };
    if (path == Paste) {
      doc = "(SEC)";
      pos = doc.size();
    } else if (path == Direct) {
      for (char c : std::string("(SEC)")) send(c);
      commit();
    } else {
      send('(');
      send(')');
      commit();
      ASSERT_EQ(doc, "()");
      send(0, Key::LEFT);
      ASSERT_EQ(pos, 1);
      for (char c : std::string("SEC")) send(c);
      commit();
      ASSERT_EQ(pos, 4);
      send(0, Key::RIGHT);
    }
    ASSERT_EQ(doc, "(SEC)");
    ASSERT_EQ(pos, 5);
    ASSERT_TRUE(shown.empty());
    for (char c : std::string("nijuudainasaiba-sekyurithi")) {
      ++strokes;
      ASSERT_NO_FATAL_FAILURE(send(c));
      const auto key = session.context().composer().GetQueryForConversion();
      if (read == Pauses && (key == "にじゅうだいな" || key == "にじゅうだいなさいばー")) {
        ASSERT_NO_FATAL_FAILURE(fire());
        std::cerr << "pause=" << shown << "\n";
      }
    }
    ASSERT_EQ(session.context().composer().GetQueryForConversion(), kReading);
    const auto ticket = probe->active;
    std::cerr << "last=" << probe->last.reading << " left=" << probe->last.left
              << " menu=";
    for (const auto& s : probe->last.surfaces) std::cerr << "[" << s << "]";
    std::cerr << "\n";
    ASSERT_NO_FATAL_FAILURE(fire());
    std::cerr << "taken=" << probe->taken << " live=" << shown << "\n";
    if (read == StaleFirst || read == PrivateFlip) {
      EXPECT_EQ(ticket, 0);
      EXPECT_NE(probe->last.reading, kReading);
    } else {
      EXPECT_NE(ticket, 0);
      EXPECT_EQ(probe->last.reading, kReading);
      EXPECT_EQ(probe->taken, ticket);
      const auto& menu = probe->last.surfaces;
      EXPECT_NE(std::find(menu.begin(), menu.end(), kTarget), menu.end());
      EXPECT_EQ(shown, kTarget);
    }
    const auto before_space = probe->submitted;
    send(0, Key::SPACE);
    EXPECT_EQ(probe->submitted, before_space);
  }
};

TEST_F(CaretReplay, EditCommitted) { Replay(Edit, Committed); }
TEST_F(CaretReplay, EditWithPreedit) { Replay(Edit, WithPreedit); }
TEST_F(CaretReplay, EditContextless) { Replay(Edit, Contextless); }
TEST_F(CaretReplay, EditStaleFirst) { Replay(Edit, StaleFirst); }
TEST_F(CaretReplay, EditLostText) { Replay(Edit, LostText); }
TEST_F(CaretReplay, EditPrivateFlip) { Replay(Edit, PrivateFlip); }
TEST_F(CaretReplay, EditPauses) { Replay(Edit, Pauses); }
TEST_F(CaretReplay, DirectInput) { Replay(Direct, Committed); }
TEST_F(CaretReplay, Pasted) { Replay(Paste, Committed); }
}  // namespace
}  // namespace mozc::session
