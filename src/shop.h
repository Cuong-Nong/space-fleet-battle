#ifndef SHOP_H
#define SHOP_H

#define ITEM_AMMO_30MM      1
#define ITEM_LASER_CANNON   2
#define ITEM_LASER_BATTERY  3
#define ITEM_MISSILE        4
#define ITEM_BASIC_ARMOR    5
#define ITEM_HEAVY_ARMOR    6

int buy_item(int fd, int item_code);

int repair_ship(int fd, int hp_amount);

#endif