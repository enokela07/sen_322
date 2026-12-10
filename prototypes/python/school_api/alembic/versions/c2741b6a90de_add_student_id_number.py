"""add student ID numbers

Revision ID: c2741b6a90de
Revises: 4392f61a8852
Create Date: 2026-12-10

"""

from typing import Sequence, Union

import sqlalchemy as sa

from alembic import op

revision: str = "c2741b6a90de"
down_revision: Union[str, Sequence[str], None] = "4392f61a8852"
branch_labels: Union[str, Sequence[str], None] = None
depends_on: Union[str, Sequence[str], None] = None


def upgrade() -> None:
    op.add_column("users", sa.Column("id_number", sa.String(length=32)))
    op.create_unique_constraint("uq_users_id_number", "users", ["id_number"])


def downgrade() -> None:
    op.drop_constraint("uq_users_id_number", "users", type_="unique")
    op.drop_column("users", "id_number")
