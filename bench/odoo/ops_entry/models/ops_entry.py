# An entry with a balance the framework keeps, and a method extended twice: the same as
# FOpsEntry, FOpsEntryTwo and FOpsEntryThree in bench/Ops.cpp.
from odoo import api, fields, models


class OpsEntry(models.Model):
    _name = "ops.entry"
    _description = "Entry"

    name = fields.Char(required=True)
    account = fields.Integer()
    debit = fields.Float()
    credit = fields.Float()
    balance = fields.Float(compute="_compute_balance", store=True)

    @api.depends("debit", "credit")
    def _compute_balance(self):
        for entry in self:
            entry.balance = entry.debit - entry.credit

    def once(self, value):
        """A method only this class defines."""
        return value + 1

    def bump(self, value):
        """A method the two classes below extend."""
        return value + 1

    def weight(self):
        """A rule about one record, from three of its fields."""
        return self.debit - self.credit + self.account


class OpsEntryTwo(models.Model):
    _inherit = "ops.entry"

    def bump(self, value):
        return super().bump(value) + 1


class OpsEntryThree(models.Model):
    _inherit = "ops.entry"

    def bump(self, value):
        return super().bump(value) + 1
