// Strata/BaseModels.h
//
// The models every database has besides its apps' own: contacts, currencies,
// their rates and companies; users, roles (res.groups), what roles may do
// (ir.model.access, ir.rule), API keys and sessions; the models themselves (ir.model), the ids data
// files give records (ir.model.data), the apps the database knows
// (ir.module.module), sequences, system parameters, scheduled jobs, and what a
// client draws: views, window actions and menus. They carry Odoo's names and
// fields. Include this to use their classes:
//
//   TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency");
//   ...
//   Order.Total = Order.CurrencyId->Round(Sum);
//
// They are in apps/base/models, a file for each model under Odoo's name (<base/models/res_partner.h>), as Odoo
// keeps them in odoo/addons/base/models; this one brings in those most apps use.
#pragma once

#include <base/models/res_country.h>
#include <base/models/res_partner.h>
#include <base/models/res_currency.h>
#include <base/models/res_company.h>
#include <base/models/ir_cron.h>
#include <base/models/ir_filters.h>
#include <base/models/ir_job.h>
#include <base/models/ir_model.h>
#include <base/models/ir_module.h>
#include <base/models/res_groups_privilege.h>
#include <base/models/res_groups.h>
#include <base/models/ir_rule.h>
#include <base/models/ir_ui_view.h>
#include <base/models/ir_actions.h>
#include <base/models/ir_notice.h>
#include <base/models/ir_printer.h>
#include <base/models/ir_ui_menu.h>
#include <base/models/ir_sequence.h>
#include <base/models/res_config.h>
#include <base/models/res_users_settings.h>
#include <base/models/ir_setting.h>
#include <base/models/ir_config_parameter.h>
#include <base/models/res_users.h>
#include <base/models/res_users_session.h>
#include <base/models/res_users_twofactor.h>
#include <base/models/res_users_passkey.h>
#include <base/models/res_company_background.h>
#include <base/models/res_users_password_link.h>
#include <base/models/res_users_agent.h>
#include "Model.h"
