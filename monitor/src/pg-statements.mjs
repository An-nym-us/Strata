// The pg_stat_statements text rule, applied again after SQL so a rejected statement can never be stored whole.
export const STATEMENT_ROW_LIMIT = 20
export const STATEMENT_TEXT_LIMIT = 300
export const STATEMENT_START_PATTERN = '^[[:space:]]*(SELECT|INSERT|UPDATE|DELETE|WITH)'

const PERMITTED_STATEMENT = /^(SELECT|INSERT|UPDATE|DELETE|WITH)/i

// Keeps only text that starts with a permitted statement keyword, trimmed and cut to 300 characters.
export function keepStatementText(text) {
  if (typeof text !== 'string') {
    return null
  }
  const trimmed = text.trim()
  if (!PERMITTED_STATEMENT.test(trimmed)) {
    return null
  }
  return trimmed.slice(0, STATEMENT_TEXT_LIMIT)
}
