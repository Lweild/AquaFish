-- AI results written by ai/predict.py: one row per node each time a minute completes,
-- plus a row whenever the status changes. Run once: Supabase -> SQL Editor -> paste -> Run.
create table public.ai_results (
  id          bigint generated always as identity primary key,
  created_at  timestamptz not null default now(),  -- gateway: older than 120 s = AI unavailable
  node_id     text not null,
  minute      timestamptz not null,                -- the 1-minute bin that was scored
  status      text not null check (status in ('normal', 'anomaly', 'unavailable')),
  score       real,                                -- null = not enough history to score
  thr         real,
  data_age_s  real,
  model       text not null
);
create index ai_results_node_created on public.ai_results (node_id, created_at desc);

alter table public.ai_results enable row level security;

-- The dashboard (publishable key) and the gateway (its logged-in user) may read.
-- Gateway query: /rest/v1/ai_results?node_id=eq.node1&order=created_at.desc&limit=1
create policy "dashboard and gateway can read ai_results"
  on public.ai_results for select to anon, authenticated using (true);

-- No insert policy on purpose: predict.py writes with the secret key, which bypasses RLS.
