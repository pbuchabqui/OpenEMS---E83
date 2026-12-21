/*
 * etpu_e83.h - Instancias e configuracoes das funcoes do eTPU_A da E83 (definidas no etpu_init.c), para quem
 * le estado ou reconfigura em tempo de execucao (adaptador do OpenEMS, firmware/openems_port/).
 * Inclui os headers da biblioteca AN4907; em C++, inclua dentro de extern "C".
 */
#ifndef ETPU_E83_H
#define ETPU_E83_H

#include <stdint.h>
#include "etpu_e83_cfg.h"
#include "etpu_util.h"
#include "etpu_crank.h"
#include "etpu_cam.h"
#include "etpu_fuel.h"
#include "etpu_spark.h"

#define CAM_LOG_SIZE  8

extern struct crank_instance_t crank_instance;
extern struct crank_config_t   crank_config;
extern struct cam_instance_t   cam_instance;
extern struct cam_config_t     cam_config;
extern struct fuel_instance_t  fuel_1_instance, fuel_2_instance, fuel_3_instance, fuel_4_instance;
extern struct fuel_config_t    fuel_config;      /* modelo: o adaptador copia e muda por cilindro */
extern struct spark_instance_t spark_1_instance, spark_2_instance, spark_3_instance, spark_4_instance;
extern struct single_spark_config_t single_spark_config[1];
extern struct spark_config_t   spark_config;     /* modelo, idem */

/* 0, ou o codigo de erro do fs_etpu_* + (canal << 16). */
int32_t e83_etpu_init(void);
void e83_etpu_start(void);

#endif /* ETPU_E83_H */
