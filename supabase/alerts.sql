-- Caretaker alerts -> Discord (course minimum: notifications).
-- The gateway inserts one row per event (POST /rest/v1/alerts); an AFTER INSERT trigger
-- posts it to the Discord webhook with pg_net. The webhook URL lives in Supabase Vault
-- under the name 'discord_webhook', so it is never on the board or in Git.
-- Run once: Supabase -> SQL Editor -> paste -> Run (applied as migration "alerts_discord").

create extension if not exists pg_net with schema extensions;

create table public.alerts (
  id          bigint generated always as identity primary key,
  created_at  timestamptz not null default now(),
  node_id     text,                                  -- null = about the gateway / whole tank
  kind        text not null,                         -- e.g. meal_skipped, stop, maintenance, stale_data
  severity    text not null default 'warn' check (severity in ('info', 'warn', 'critical')),
  title       text not null,
  detail      text,
  discord_req bigint                                 -- pg_net request id; null = not sent (no webhook)
);
create index alerts_created on public.alerts (created_at desc);

alter table public.alerts enable row level security;

-- Dashboard (publishable key) and gateway may read.
create policy "dashboard and gateway can read alerts"
  on public.alerts for select to anon, authenticated using (true);

-- Only the gateway's Supabase user may insert (same user as public.readings).
create policy "gateway can insert alerts"
  on public.alerts for insert to authenticated
  with check ((select auth.uid()) = 'dbc0ee20-7268-4795-ab34-90e1ac7c9e47'::uuid);

-- Sends the new row to Discord. Never fails the insert: a missing webhook or a pg_net
-- error only leaves discord_req null (the alert is still stored and shown on the dashboard).
create or replace function public.alerts_to_discord()
returns trigger
language plpgsql
security definer
set search_path = ''
as $$
declare
  url   text;
  req   bigint;
  color int := case new.severity when 'critical' then 15158332   -- red
                                 when 'warn'     then 15844367   -- yellow
                                 else 3447003 end;               -- blue
begin
  select decrypted_secret into url from vault.decrypted_secrets where name = 'discord_webhook' limit 1;
  if url is null then
    return new;
  end if;

  select net.http_post(
    url     := url,
    headers := '{"Content-Type": "application/json"}'::jsonb,
    body    := jsonb_build_object(
      'username', 'AquaFish',
      'allowed_mentions', jsonb_build_object('parse', '[]'::jsonb),
      -- jsonb_strip_nulls drops an empty description ("Meal served" has none).
      'embeds', jsonb_build_array(jsonb_strip_nulls(jsonb_build_object(
        'title',       left(new.title, 256),
        'description', nullif(left(coalesce(new.detail, ''), 4000), ''),
        'color',       color,
        'timestamp',   to_char(new.created_at at time zone 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"'),
        'footer',      jsonb_build_object('text',
                         coalesce(new.node_id, 'gateway') || ' · ' || new.kind || ' · ' || new.severity)
      )))
    )
  ) into req;

  update public.alerts set discord_req = req where id = new.id;
  return new;
exception when others then
  raise warning 'alerts_to_discord: %', sqlerrm;
  return new;
end;
$$;

revoke execute on function public.alerts_to_discord() from public, anon, authenticated;

create trigger alerts_to_discord
  after insert on public.alerts
  for each row execute function public.alerts_to_discord();

-- Check a sent alert:  select id, status_code, content from net._http_response order by id desc limit 5;
