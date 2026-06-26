export const MOCK_MARKETS = [
  {
    id: 1,
    title: 'Will Bitcoin exceed $150k by Dec 2026?',
    description: 'Resolves YES if BTC/USD exceeds $150,000 on any major exchange before December 31, 2026.',
    state: 'OPEN',
    yes_price: 62,
    no_price: 38,
    volume: 284750,
    created_at: '2026-06-20T10:00:00Z',
    creator_id: 1
  },
  {
    id: 2,
    title: 'Will GPT-5 be released before September 2026?',
    description: 'Resolves YES if OpenAI publicly releases GPT-5 for general access.',
    state: 'OPEN',
    yes_price: 45,
    no_price: 55,
    volume: 192300,
    created_at: '2026-06-15T08:00:00Z',
    creator_id: 2
  },
  {
    id: 3,
    title: 'Will SpaceX Starship complete orbital flight in 2026?',
    description: 'Full orbital flight with successful re-entry and landing.',
    state: 'IPO',
    yes_price: 78,
    no_price: 22,
    volume: 56200,
    ipo_end_time: new Date(Date.now() + 3600000).toISOString(),
    created_at: '2026-06-25T14:00:00Z',
    creator_id: 3
  },
  {
    id: 4,
    title: 'US Federal Reserve rate cut in July 2026?',
    description: 'Will the Fed announce at least a 25bp rate cut at the July FOMC meeting?',
    state: 'OPEN',
    yes_price: 33,
    no_price: 67,
    volume: 445100,
    created_at: '2026-06-10T09:00:00Z',
    creator_id: 1
  },
  {
    id: 5,
    title: 'Will Apple announce AR glasses at WWDC 2027?',
    description: 'Resolves YES if Apple reveals dedicated AR glasses hardware.',
    state: 'OPEN',
    yes_price: 28,
    no_price: 72,
    volume: 127800,
    created_at: '2026-06-22T11:00:00Z',
    creator_id: 4
  },
  {
    id: 6,
    title: 'Will Ethereum merge to full sharding by 2027?',
    description: 'Full danksharding implementation on Ethereum mainnet.',
    state: 'CLOSED',
    yes_price: 85,
    no_price: 15,
    volume: 892400,
    winning_side: 'NO',
    created_at: '2026-01-05T10:00:00Z',
    creator_id: 2
  },
  {
    id: 7,
    title: 'FIFA World Cup 2026: Will Brazil win?',
    description: 'Resolves YES if Brazil national team wins the 2026 FIFA World Cup.',
    state: 'IPO',
    yes_price: 18,
    no_price: 82,
    volume: 31500,
    ipo_end_time: new Date(Date.now() + 900000).toISOString(),
    created_at: '2026-06-26T01:00:00Z',
    creator_id: 5
  },
  {
    id: 8,
    title: 'Will global average temperature exceed 1.5°C in 2026?',
    description: 'Based on NASA GISS annual average anomaly exceeding 1.5°C above pre-industrial.',
    state: 'OPEN',
    yes_price: 71,
    no_price: 29,
    volume: 203600,
    created_at: '2026-06-18T16:00:00Z',
    creator_id: 3
  }
];

export const MOCK_ORDERBOOK = {
  bids: [
    { price: 62, quantity: 150 },
    { price: 61, quantity: 230 },
    { price: 60, quantity: 340 },
    { price: 59, quantity: 180 },
    { price: 58, quantity: 420 },
    { price: 57, quantity: 290 },
    { price: 55, quantity: 510 },
    { price: 53, quantity: 180 },
  ],
  asks: [
    { price: 63, quantity: 120 },
    { price: 64, quantity: 280 },
    { price: 65, quantity: 190 },
    { price: 66, quantity: 350 },
    { price: 67, quantity: 240 },
    { price: 68, quantity: 160 },
    { price: 70, quantity: 430 },
    { price: 72, quantity: 220 },
  ]
};

export const MOCK_TRADES = [
  { id: 1, market_id: 1, side: 'YES', price: 62, quantity: 50, timestamp: new Date(Date.now() - 5000).toISOString(), user_id: 2 },
  { id: 2, market_id: 1, side: 'NO', price: 38, quantity: 30, timestamp: new Date(Date.now() - 12000).toISOString(), user_id: 3 },
  { id: 3, market_id: 4, side: 'YES', price: 33, quantity: 100, timestamp: new Date(Date.now() - 25000).toISOString(), user_id: 1 },
  { id: 4, market_id: 2, side: 'NO', price: 55, quantity: 75, timestamp: new Date(Date.now() - 40000).toISOString(), user_id: 4 },
  { id: 5, market_id: 1, side: 'YES', price: 61, quantity: 200, timestamp: new Date(Date.now() - 55000).toISOString(), user_id: 5 },
  { id: 6, market_id: 8, side: 'YES', price: 71, quantity: 45, timestamp: new Date(Date.now() - 70000).toISOString(), user_id: 2 },
  { id: 7, market_id: 5, side: 'NO', price: 72, quantity: 60, timestamp: new Date(Date.now() - 90000).toISOString(), user_id: 1 },
  { id: 8, market_id: 1, side: 'YES', price: 63, quantity: 150, timestamp: new Date(Date.now() - 120000).toISOString(), user_id: 3 },
];

export const generateMockMonitorData = () => ({
  threadPool: {
    active: Math.floor(Math.random() * 6) + 2,
    total: 8
  },
  queueDepth: Math.floor(Math.random() * 25),
  lockStatus: {
    readers: Math.floor(Math.random() * 12),
    writerActive: Math.random() > 0.7
  },
  dbConnections: {
    active: Math.floor(Math.random() * 8) + 1,
    poolSize: 10
  },
  tradesPerSec: Math.floor(Math.random() * 150) + 20
});
