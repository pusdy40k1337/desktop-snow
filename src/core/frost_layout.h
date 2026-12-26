#pragma once
// Generated from the supplied Frost V9 assets/layout.json.
namespace snow {
enum class FrostArt : int { Star, Ball, Goldball, Jade, Wreath, Cane, Sock, Bell, Tree, Hat, Scarf, Snowman, Bird, Santa, GiftGreen, GiftGold, GiftRed, GiftIvory, TreeBare };
struct FrostSprite { float w,h,ax,ay; };
constexpr FrostSprite kFrostSprites[] = {
  {52.0000000f, 48.0000000f, 26.0000000f, 3.0000000f},
  {32.0000000f, 40.0000000f, 16.0000000f, 4.0000000f},
  {32.0000000f, 40.0000000f, 16.0000000f, 4.0000000f},
  {32.0000000f, 40.0000000f, 16.0000000f, 4.0000000f},
  {74.0000000f, 80.0000000f, 37.0000000f, 5.0000000f},
  {52.0000000f, 64.0000000f, 24.0000000f, 5.0000000f},
  {56.0000000f, 68.0000000f, 33.0000000f, 5.0000000f},
  {60.0000000f, 60.0000000f, 25.0000000f, 10.0000000f},
  {148.0000000f, 184.0000000f, 74.0000000f, 179.0000000f},
  {88.0000000f, 72.0000000f, 44.0000000f, 58.0000000f},
  {112.0000000f, 76.0000000f, 52.0000000f, 22.0000000f},
  {168.0000000f, 192.0000000f, 84.0000000f, 180.0000000f},
  {72.0000000f, 64.0000000f, 38.0000000f, 56.0000000f},
  {160.0000000f, 256.0000000f, 160.0000000f, 108.0000000f},
  {48.0000000f, 56.0000000f, 24.0000000f, 51.0000000f},
  {48.0000000f, 56.0000000f, 24.0000000f, 51.0000000f},
  {48.0000000f, 56.0000000f, 24.0000000f, 51.0000000f},
  {48.0000000f, 56.0000000f, 24.0000000f, 51.0000000f},
  {148.0000000f, 184.0000000f, 74.0000000f, 179.0000000f},
};
struct FrostPlacement { FrostArt art; float x, distance, angle, scale; bool hook; };
constexpr FrostPlacement kFrostLayout[] = {
  {FrostArt::Star, 144.0000000f, 51.0000000f, -0.1400000f, 0.8800000f, true},
  {FrostArt::Ball, 217.0000000f, 103.0000000f, 0.1000000f, 1.0400000f, true},
  {FrostArt::Wreath, 312.0000000f, 50.0000000f, -0.0800000f, 1.0300000f, true},
  {FrostArt::Cane, 411.0000000f, 87.0000000f, -0.0400000f, 0.9200000f, true},
  {FrostArt::Goldball, 526.0000000f, 32.0000000f, 0.1000000f, 1.0000000f, true},
  {FrostArt::Bell, 767.0000000f, 49.0000000f, -0.0800000f, 0.9500000f, true},
  {FrostArt::Star, 981.0000000f, 25.0000000f, 0.1200000f, 0.7400000f, true},
  {FrostArt::Ball, 1224.0000000f, 61.0000000f, 0.1000000f, 1.0000000f, true},
  {FrostArt::Cane, 1430.0000000f, 29.0000000f, 0.1300000f, 0.8600000f, true},
  {FrostArt::Star, 1547.0000000f, 80.0000000f, -0.1800000f, 0.9000000f, true},
  {FrostArt::Sock, 1648.0000000f, 48.0000000f, 0.1300000f, 0.9600000f, true},
  {FrostArt::Jade, 1753.0000000f, 107.0000000f, 0.0900000f, 1.0500000f, true},
  {FrostArt::Bell, 1843.0000000f, 48.0000000f, 0.0600000f, 1.0500000f, true},
  {FrostArt::Tree, 93.0000000f, 2.0000000f, 0.0000000f, 1.1200000f, false},
  {FrostArt::GiftRed, 48.0000000f, 4.0000000f, -0.0450000f, 0.8600000f, false},
  {FrostArt::GiftGold, 83.0000000f, 2.0000000f, 0.0000000f, 0.6100000f, false},
  {FrostArt::GiftGreen, 137.0000000f, 3.0000000f, 0.0150000f, 0.9800000f, false},
  {FrostArt::Snowman, 225.0000000f, 6.0000000f, 0.0000000f, 0.9300000f, false},
  {FrostArt::GiftGold, 1640.0000000f, 4.0000000f, 0.0400000f, 0.7600000f, false},
  {FrostArt::GiftIvory, 1688.0000000f, 4.0000000f, 0.0000000f, 1.1800000f, false},
  {FrostArt::Bird, 1690.0000000f, 55.0000000f, 0.0000000f, 0.9000000f, false},
  {FrostArt::GiftRed, 1726.0000000f, 2.0000000f, 0.0000000f, 0.8500000f, false},
};
}  // namespace snow
