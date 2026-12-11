# A journal entry line, more or less: the same seven fields and four indexes as FBigEntry in bench/BigTable.cpp.
from odoo import fields, models


class BigEntry(models.Model):
    _name = "big.entry"
    _description = "Entry"

    name = fields.Char(required=True)
    journal = fields.Char(index=True)
    account = fields.Integer(index=True)
    debit = fields.Float()
    credit = fields.Float()
    day = fields.Date(index=True)
    reconciled = fields.Boolean()
